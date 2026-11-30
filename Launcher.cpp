#include "Launcher.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>
#include <algorithm>

namespace Config {
    const QString MoonlightBinaryPath = QStringLiteral("/usr/bin/moonlight-qt");
}

namespace {

QString toLocalPath(const QString &pathOrUrl)
{
    if (pathOrUrl.startsWith(QLatin1String("file:")))
        return QUrl(pathOrUrl).toLocalFile();
    return pathOrUrl;
}

bool isDesktopEntry(const QFileInfo &fi)
{
    return fi.suffix().compare(QLatin1String("desktop"), Qt::CaseInsensitive) == 0;
}

// The [Desktop Entry] group of a .desktop file (unlocalised keys only).
QHash<QString, QString> readDesktopEntry(const QString &path)
{
    QHash<QString, QString> keys;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return keys;

    QTextStream in(&f);
    bool inEntry = false;
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.startsWith('[')) {
            inEntry = (line == QLatin1String("[Desktop Entry]"));
            continue;
        }
        if (!inEntry)
            continue;
        const int eq = line.indexOf('=');
        if (eq <= 0)
            continue;
        const QString key = line.left(eq).trimmed();
        if (!keys.contains(key))
            keys.insert(key, line.mid(eq + 1).trimmed());
    }
    return keys;
}

bool desktopEntryUsable(const QHash<QString, QString> &e)
{
    if (e.value(QStringLiteral("Hidden")).compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
        return false;
    const QString type = e.value(QStringLiteral("Type"), QStringLiteral("Application"));
    return type == QLatin1String("Application") && !e.value(QStringLiteral("Exec")).isEmpty();
}

// Resolves the Icon= value: an absolute path, or a theme icon name looked up
// in the usual icon directories. Returns a file path, or an empty string.
QString resolveIcon(const QString &icon, const QString &desktopFileDir)
{
    if (icon.isEmpty())
        return {};

    if (QDir::isAbsolutePath(icon))
        return QFileInfo(icon).isFile() ? icon : QString();

    // Be forgiving about icons given relative to the .desktop file.
    const QFileInfo beside(QDir(desktopFileDir).filePath(icon));
    if (beside.isFile())
        return beside.absoluteFilePath();

    const QStringList exts = { QStringLiteral("svg"), QStringLiteral("png"), QStringLiteral("xpm") };
    // Icon names may already include an extension.
    const bool hasExt = exts.contains(QFileInfo(icon).suffix().toLower());

    QStringList dataDirs = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    dataDirs << QStringLiteral("/usr/local/share") << QStringLiteral("/usr/share");
    dataDirs.removeDuplicates();

    QStringList themes;
    if (!QIcon::themeName().isEmpty())
        themes << QIcon::themeName();
    themes << QStringLiteral("hicolor");

    const QStringList sizes = { QStringLiteral("scalable"), QStringLiteral("512x512"),
                                QStringLiteral("256x256"), QStringLiteral("128x128"),
                                QStringLiteral("96x96"), QStringLiteral("64x64"),
                                QStringLiteral("48x48"), QStringLiteral("32x32") };

    auto tryFile = [&](const QString &dir, const QString &name) -> QString {
        if (hasExt) {
            const QString p = dir + '/' + name;
            return QFileInfo(p).isFile() ? p : QString();
        }
        for (const QString &ext : exts) {
            const QString p = dir + '/' + name + '.' + ext;
            if (QFileInfo(p).isFile())
                return p;
        }
        return {};
    };

    for (const QString &data : std::as_const(dataDirs)) {
        for (const QString &theme : std::as_const(themes)) {
            for (const QString &size : sizes) {
                const QString p = tryFile(data + "/icons/" + theme + '/' + size + "/apps", icon);
                if (!p.isEmpty())
                    return p;
            }
        }
        const QString p = tryFile(data + "/pixmaps", icon);
        if (!p.isEmpty())
            return p;
    }
    return {};
}

// Splits an Exec= value into program + arguments, dropping the field codes
// (%f, %U, ...) because nothing is passed to a game when it is started.
QStringList parseExec(const QString &exec)
{
    QStringList result;
    for (const QString &token : QProcess::splitCommand(exec)) {
        QString out;
        bool onlyFieldCode = false;
        for (int i = 0; i < token.size(); ++i) {
            if (token[i] == '%' && i + 1 < token.size()) {
                const QChar c = token[i + 1];
                ++i;
                if (c == '%')
                    out += '%';
                else
                    onlyFieldCode = true;   // dropped; token may become empty
            } else {
                out += token[i];
            }
        }
        if (out.isEmpty() && onlyFieldCode)
            continue;
        result << out;
    }
    return result;
}

bool launchDesktopEntry(const QString &path)
{
    const QFileInfo fi(path);
    const QHash<QString, QString> entry = readDesktopEntry(path);
    if (!desktopEntryUsable(entry)) {
        qWarning() << "[Launcher] not a launchable desktop entry:" << path;
        return false;
    }

    QStringList argv = parseExec(entry.value(QStringLiteral("Exec")));
    if (argv.isEmpty()) {
        qWarning() << "[Launcher] empty Exec in" << path;
        return false;
    }

    if (entry.value(QStringLiteral("Terminal")).compare(QLatin1String("true"), Qt::CaseInsensitive) == 0)
        argv = QStringList{ QStringLiteral("xterm"), QStringLiteral("-e") } + argv;

    QString workDir = entry.value(QStringLiteral("Path"));
    if (workDir.isEmpty() || !QDir(workDir).exists())
        workDir = fi.absolutePath();

    const QString program = argv.takeFirst();
    qInfo() << "[Launcher] starting" << program << argv << "from" << path;
    return QProcess::startDetached(program, argv, workDir);
}

bool launchExecutable(const QFileInfo &fi)
{
    qInfo() << "[Launcher] starting" << fi.absoluteFilePath();
    return QProcess::startDetached(fi.absoluteFilePath(), {}, fi.absolutePath());
}

} // namespace

bool Launcher::launch(const QString &path)
{
    const QFileInfo target(toLocalPath(path));

    if (target.isFile()) {
        if (isDesktopEntry(target))
            return launchDesktopEntry(target.absoluteFilePath());
        if (target.isExecutable())
            return launchExecutable(target);
    }

    // Legacy: `path` is a thumbnail, the executable lies next to it.
    const QString base = target.absolutePath() + '/' + target.completeBaseName();
    for (const QString &suffix : { QStringLiteral(".sh"), QStringLiteral(".AppImage"), QString() }) {
        const QFileInfo candidate(base + suffix);
        if (candidate.isFile() && candidate.isExecutable() && candidate != target) {
            return launchExecutable(candidate);
        }
    }
    qWarning() << "[Launcher] nothing to launch for" << path;
    return false;
}

QVariantList Launcher::listGames(const QString &folder) const
{
    struct Game { QString name, path, icon; };
    QList<Game> games;

    const QDir dir(toLocalPath(folder));
    const QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : files) {
        Game g;
        g.path = fi.absoluteFilePath();
        g.name = fi.completeBaseName();

        if (isDesktopEntry(fi)) {
            const QHash<QString, QString> entry = readDesktopEntry(g.path);
            if (!desktopEntryUsable(entry))
                continue;
            if (!entry.value(QStringLiteral("Name")).isEmpty())
                g.name = entry.value(QStringLiteral("Name"));
            const QString icon = resolveIcon(entry.value(QStringLiteral("Icon")), fi.absolutePath());
            if (!icon.isEmpty())
                g.icon = QUrl::fromLocalFile(icon).toString();
        } else if (!fi.isExecutable()) {
            continue;
        }
        games.append(g);
    }

    std::sort(games.begin(), games.end(), [](const Game &a, const Game &b) {
        return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
    });

    QVariantList result;
    for (const Game &g : std::as_const(games)) {
        result.append(QVariantMap{ { QStringLiteral("name"), g.name },
                                   { QStringLiteral("path"), g.path },
                                   { QStringLiteral("icon"), g.icon } });
    }
    return result;
}

bool Launcher::launchMoonlight()
{
    const QFileInfo binInfo(Config::MoonlightBinaryPath);
    if (!binInfo.exists() || !binInfo.isExecutable()) {
        qWarning() << "[Launcher] Error with binary path:" << Config::MoonlightBinaryPath;
        return false;
    }

    qInfo() << "[Launcher] Starting:" << Config::MoonlightBinaryPath;
    return QProcess::startDetached(Config::MoonlightBinaryPath, {});
}
