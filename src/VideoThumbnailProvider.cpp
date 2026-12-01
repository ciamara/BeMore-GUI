#include "VideoThumbnailProvider.h"
 
#include <QImage>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QRandomGenerator>
#include <QRunnable>
#include <QUrl>
 
#include <algorithm>
#include <atomic>
#include <memory>
 
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libswscale/swscale.h>
}
 
namespace {
 
// ---------------------------------------------------------------- RAII helpers
struct FormatCtxDeleter { void operator()(AVFormatContext *c) const { avformat_close_input(&c); } };
struct CodecCtxDeleter  { void operator()(AVCodecContext *c)  const { avcodec_free_context(&c); } };
struct FrameDeleter     { void operator()(AVFrame *f)         const { av_frame_free(&f); } };
struct PacketDeleter    { void operator()(AVPacket *p)        const { av_packet_free(&p); } };
struct SwsDeleter       { void operator()(SwsContext *c)      const { sws_freeContext(c); } };
 
using FormatCtxPtr = std::unique_ptr<AVFormatContext, FormatCtxDeleter>;
using CodecCtxPtr  = std::unique_ptr<AVCodecContext, CodecCtxDeleter>;
using FramePtr     = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr    = std::unique_ptr<AVPacket, PacketDeleter>;
using SwsPtr       = std::unique_ptr<SwsContext, SwsDeleter>;
 
QString avErrorString(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}
 
constexpr int64_t kMaxWindowUs = 60LL * AV_TIME_BASE; // "first minute"
 
// ------------------------------------------------------------ decoding routine
 
// Seeks to targetUs and decodes forward until a frame with pts >= target is
// found (or the stream ends, in which case the last decoded frame is kept).
bool decodeFrameNear(AVFormatContext *fmt, AVCodecContext *dec, const AVStream *st,
                     int64_t targetUs, AVFrame *out, const std::atomic_bool &cancelled)
{
    int64_t targetTs = av_rescale_q(targetUs, AV_TIME_BASE_Q, st->time_base);
    if (st->start_time != AV_NOPTS_VALUE)
        targetTs += st->start_time;
 
    // Failure to seek is not fatal: we just decode from wherever we are.
    av_seek_frame(fmt, st->index, targetTs, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(dec);
 
    PacketPtr pkt(av_packet_alloc());
    FramePtr tmp(av_frame_alloc());
    if (!pkt || !tmp)
        return false;
 
    bool haveFrame = false;
 
    while (!cancelled) {
        int r = av_read_frame(fmt, pkt.get());
        const bool eof = (r == AVERROR_EOF);
        if (r < 0 && !eof)
            break;
 
        if (eof) {
            avcodec_send_packet(dec, nullptr); // enter draining mode
        } else {
            if (pkt->stream_index != st->index) {
                av_packet_unref(pkt.get());
                continue;
            }
            r = avcodec_send_packet(dec, pkt.get());
            av_packet_unref(pkt.get());
            if (r < 0 && r != AVERROR(EAGAIN))
                continue; // skip undecodable packet
        }
 
        while (avcodec_receive_frame(dec, tmp.get()) >= 0) {
            av_frame_unref(out);
            av_frame_move_ref(out, tmp.get());
            haveFrame = true;
 
            const int64_t pts = out->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE || pts >= targetTs)
                return true;
        }
 
        if (eof)
            break;
    }
    return haveFrame;
}
 
QImage extractRandomFrame(const QString &idOrPath, const QSize &requestedSize,
                          const std::atomic_bool &cancelled, QString *error)
{
    // --- resolve the path -----------------------------------------------------
    QString path = idOrPath;
    if (path.startsWith(QLatin1String("file:")))
        path = QUrl(path).toLocalFile();
 
    // --- open container -------------------------------------------------------
    AVFormatContext *rawFmt = nullptr;
    int r = avformat_open_input(&rawFmt, path.toUtf8().constData(), nullptr, nullptr);
    if (r < 0) {
        *error = QStringLiteral("Cannot open '%1': %2").arg(path, avErrorString(r));
        return {};
    }
    FormatCtxPtr fmt(rawFmt);
 
    if ((r = avformat_find_stream_info(fmt.get(), nullptr)) < 0) {
        *error = QStringLiteral("Cannot read stream info: %1").arg(avErrorString(r));
        return {};
    }
 
    // --- find video stream + open decoder ---------------------------------------
    const int streamIdx = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIdx < 0) {
        *error = QStringLiteral("No video stream found in '%1'").arg(path);
        return {};
    }
    const AVStream *st = fmt->streams[streamIdx];
 
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        *error = QStringLiteral("No decoder available for this video codec");
        return {};
    }
 
    CodecCtxPtr dec(avcodec_alloc_context3(codec));
    if (!dec || avcodec_parameters_to_context(dec.get(), st->codecpar) < 0) {
        *error = QStringLiteral("Cannot set up decoder context");
        return {};
    }
    dec->thread_count = 0; // let FFmpeg pick
    if ((r = avcodec_open2(dec.get(), codec, nullptr)) < 0) {
        *error = QStringLiteral("Cannot open decoder: %1").arg(avErrorString(r));
        return {};
    }
 
    // --- pick a random time within the first minute ----------------------------
    int64_t windowUs = kMaxWindowUs;
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        windowUs = std::min(windowUs, fmt->duration);
 
    const int64_t targetUs =
        static_cast<int64_t>(QRandomGenerator::global()->bounded(static_cast<quint64>(windowUs)));
 
    // --- decode (fall back to the very first frame if that fails) --------------
    FramePtr frame(av_frame_alloc());
    if (!frame) {
        *error = QStringLiteral("Out of memory");
        return {};
    }
 
    bool ok = decodeFrameNear(fmt.get(), dec.get(), st, targetUs, frame.get(), cancelled);
    if (!ok && !cancelled && targetUs != 0)
        ok = decodeFrameNear(fmt.get(), dec.get(), st, 0, frame.get(), cancelled);
 
    if (cancelled)
        return {};
    if (!ok) {
        *error = QStringLiteral("Could not decode a frame from '%1'").arg(path);
        return {};
    }
 
    // --- work out output size (only ever scale down) ---------------------------
    const QSize srcSize(frame->width, frame->height);
    QSize outSize = srcSize;
    if (requestedSize.width() > 0 || requestedSize.height() > 0) {
        const QSize bound(requestedSize.width()  > 0 ? requestedSize.width()  : srcSize.width(),
                          requestedSize.height() > 0 ? requestedSize.height() : srcSize.height());
        const QSize scaled = srcSize.scaled(bound, Qt::KeepAspectRatio);
        if (scaled.width() < srcSize.width() && scaled.height() < srcSize.height())
            outSize = scaled;
    }
 
    // --- convert to RGB888 QImage ------------------------------------------------
    SwsPtr sws(sws_getContext(frame->width, frame->height,
                              static_cast<AVPixelFormat>(frame->format),
                              outSize.width(), outSize.height(), AV_PIX_FMT_RGB24,
                              SWS_BILINEAR, nullptr, nullptr, nullptr));
    if (!sws) {
        *error = QStringLiteral("Cannot create pixel format converter");
        return {};
    }
 
    QImage image(outSize, QImage::Format_RGB888);
    uint8_t *dstData[4]  = { image.bits(), nullptr, nullptr, nullptr };
    int      dstLines[4] = { static_cast<int>(image.bytesPerLine()), 0, 0, 0 };
 
    sws_scale(sws.get(), frame->data, frame->linesize, 0, frame->height, dstData, dstLines);
    return image;
}
 
// ------------------------------------------------------------ async plumbing
 
class FrameRunnable : public QObject, public QRunnable
{
    Q_OBJECT
public:
    FrameRunnable(QString path, QSize size, std::shared_ptr<std::atomic_bool> cancelled)
        : m_path(std::move(path)), m_size(size), m_cancelled(std::move(cancelled)) {}
 
    void run() override
    {
        QImage image;
        QString error;
        if (!*m_cancelled)
            image = extractRandomFrame(m_path, m_size, *m_cancelled, &error);
        emit done(image, error);
    }
 
signals:
    void done(QImage image, QString error);
 
private:
    QString m_path;
    QSize m_size;
    std::shared_ptr<std::atomic_bool> m_cancelled;
};
 
class FrameResponse : public QQuickImageResponse
{
    Q_OBJECT
public:
    FrameResponse(const QString &path, const QSize &size, QThreadPool *pool)
        : m_cancelled(std::make_shared<std::atomic_bool>(false))
    {
        auto *task = new FrameRunnable(path, size, m_cancelled);
        connect(task, &FrameRunnable::done, this, &FrameResponse::handleDone);
        pool->start(task); // pool owns and deletes the runnable
    }
 
    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }
 
    QString errorString() const override { return m_error; }
 
    void cancel() override { m_cancelled->store(true); }
 
private slots:
    void handleDone(QImage image, QString error)
    {
        m_image = std::move(image);
        m_error = std::move(error);
        emit finished();
    }
 
private:
    std::shared_ptr<std::atomic_bool> m_cancelled;
    QImage m_image;
    QString m_error;
};
 
} // namespace
 
// ---------------------------------------------------------------- provider
 
VideoThumbnailProvider::VideoThumbnailProvider(int maxThreads)
{
    m_pool.setMaxThreadCount(std::max(1, maxThreads));
}
 
QQuickImageResponse *VideoThumbnailProvider::requestImageResponse(const QString &id,
                                                              const QSize &requestedSize)
{
    const QString path = QString::fromUtf8(
        QByteArray::fromBase64(id.toLatin1(), QByteArray::Base64UrlEncoding));
    return new FrameResponse(path, requestedSize, &m_pool);
}

QString VideoThumbnailProvider::sourceFor(const QString &filePath)
{
    // base64url keeps arbitrary file names intact inside the URL
    const QByteArray id = filePath.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                                      | QByteArray::OmitTrailingEquals);
    return QStringLiteral("image://") + QLatin1String(providerId) + QLatin1Char('/')
           + QString::fromLatin1(id);
}

#include "VideoThumbnailProvider.moc"
