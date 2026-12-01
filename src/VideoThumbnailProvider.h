#ifndef VIDEOTHUMBNAILPROVIDER_H
#define VIDEOTHUMBNAILPROVIDER_H

#include <QQuickAsyncImageProvider>
#include <QThreadPool>

class VideoThumbnailProvider : public QQuickAsyncImageProvider
{
public:
    static constexpr const char *providerId = "videothumb";
    explicit VideoThumbnailProvider(int maxThreads = 1);

    QQuickImageResponse *requestImageResponse(const QString &id,
                                              const QSize &requestedSize) override;

    static QString sourceFor(const QString &filePath);
private:
    QThreadPool m_pool;
};

#endif // VIDEOTHUMBNAILPROVIDER_H
