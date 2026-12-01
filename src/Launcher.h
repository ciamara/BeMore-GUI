#ifndef LAUNCHER_H
#define LAUNCHER_H

#include <QObject>
#include <QVariantList>

class Launcher : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    // Starts a game. Accepts a local path or a file:// URL of:
    //  - a .desktop entry (its Exec/Path/Terminal keys are honoured),
    //  - an executable file (binary, shell script, AppImage...),
    //  - (legacy) a thumbnail whose executable sits next to it with the same base name.
    Q_INVOKABLE bool launch(const QString &path);
    Q_INVOKABLE bool launchMoonlight();

    // Lists everything launchable in a folder (local path or file:// URL):
    // executable files and desktop entries, sorted by name.
    // Each item is a map: { name, path, icon }. "icon" is a file:// URL, or an
    // empty string when no usable icon is defined (the UI picks its default).
    Q_INVOKABLE QVariantList listGames(const QString &folder) const;
};

#endif // LAUNCHER_H
