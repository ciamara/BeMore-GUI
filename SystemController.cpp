#include "SystemController.h"
#include <QDebug>
#include <QFileInfo>
#include <QProcess>

bool SystemController::shutdown()
{
    return QProcess::startDetached("shutdown", {"-h", "now"});
}
