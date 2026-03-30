/*
    SPDX-FileCopyrightText: 2023 Er2 <er2@dismail.de>

    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "fs/freebsdswap.h"

#include "util/externalcommand.h"
#include "util/report.h"

#include <KLocalizedString>

#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>

#ifdef Q_OS_FREEBSD
#include <sys/types.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/vmmeter.h>
#include <vm/vm_param.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#endif

namespace FS
{
FileSystem::CommandSupportType freebsdswap::m_Create = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_Grow = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_Shrink = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_Move = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_Copy = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_GetUsed = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_GetLabel = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_SetLabel = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_GetUUID = FileSystem::cmdSupportNone;
FileSystem::CommandSupportType freebsdswap::m_UpdateUUID = FileSystem::cmdSupportNone;

freebsdswap::freebsdswap(qint64 firstsector, qint64 lastsector, qint64 sectorsused, const QString& label, const QVariantMap& features) :
    FileSystem(firstsector, lastsector, sectorsused, label, features, FileSystem::Type::FreeBSDSwap)
{
}

void freebsdswap::init()
{
#ifdef Q_OS_FREEBSD
    m_Create = cmdSupportFileSystem;
#else
    m_Create = findExternal(QStringLiteral("swapctl")) ? cmdSupportFileSystem : cmdSupportNone;
#endif
    m_Shrink = cmdSupportFileSystem;
    m_Grow = cmdSupportFileSystem;
    m_SetLabel = cmdSupportNone;
    m_UpdateUUID = cmdSupportNone;
    m_GetLabel = cmdSupportCore;
    m_GetUsed = cmdSupportFileSystem;
    m_Copy = cmdSupportNone;
    m_Move = cmdSupportCore;
    m_GetUUID = cmdSupportNone;
}

bool freebsdswap::supportToolFound() const
{
    // UUID and labels are always unsupported by FreeBSD swap
    // everything other should be not cmdSupportNone
    return
        m_GetUsed != cmdSupportNone &&
        m_GetLabel != cmdSupportNone &&
        m_SetLabel != cmdSupportNone &&
        m_Create != cmdSupportNone &&
//         m_Check != cmdSupportNone &&
//         m_UpdateUUID != cmdSupportNone &&
//         m_Grow != cmdSupportNone &&
//         m_Shrink != cmdSupportNone &&
//         m_Copy != cmdSupportNone &&
        m_Move != cmdSupportNone; // &&
//         m_Backup != cmdSupportNone &&
//         m_GetUUID != cmdSupportNone;
}

bool freebsdswap::create(Report&, const QString&)
{
    // FreeBSD swap doesn't need to be prepared

    return true;
}

QString freebsdswap::mountTitle() const
{
    return xi18nc("@title:menu", "Activate swap");
}

QString freebsdswap::unmountTitle() const
{
    return xi18nc("@title:menu", "Deactivate swap");
}

bool freebsdswap::canMount(const QString&, const QString& mountPoint) const {
    // FreeBSD swap doesn't need mount point to activate
    return mountPoint != QStringLiteral("/");
}

bool freebsdswap::mount(Report& report, const QString& deviceNode, const QString&)
{
#ifdef Q_OS_FREEBSD
    if (::swapon(deviceNode.toLocal8Bit().constData()) == 0)
        return true;
    report.line() << xi18nc("@info:status", "Failed to activate swap on %1: %2", deviceNode, QString::fromLocal8Bit(::strerror(errno)));
    return false;
#else
    // On FreeBSD, swapctl, swapoff and swapon are hardlinks to the same executable

    ExternalCommand cmd(report, QStringLiteral("swapon"), { deviceNode });
    return cmd.run(-1) && cmd.exitCode() == 0;
#endif
}

bool freebsdswap::unmount(Report& report, const QString& deviceNode)
{
#ifdef Q_OS_FREEBSD
    // On FreeBSD, swapoff takes a second argument (flags). 0 is usually fine for default behavior.
    if (::swapoff(deviceNode.toLocal8Bit().constData(), 0) == 0)
        return true;
    report.line() << xi18nc("@info:status", "Failed to deactivate swap on %1: %2", deviceNode, QString::fromLocal8Bit(::strerror(errno)));
    return false;
#else
    ExternalCommand cmd(report, QStringLiteral("swapoff"), { deviceNode });
    return cmd.run(-1) && cmd.exitCode() == 0;
#endif
}

qint64 freebsdswap::readUsedCapacity(const QString& deviceNode) const
{
#ifdef Q_OS_FREEBSD
    int nswap = 0;
    size_t sz = sizeof(int);
    if (::sysctlbyname("vm.nswapdev", &nswap, &sz, NULL, 0) != 0 || nswap <= 0)
        return -1;
    
    struct xswdev *sw = (struct xswdev *)malloc(nswap * sizeof(*sw));
    if (!sw)
        return -1;

    sz = nswap * sizeof(*sw);
    if (::sysctlbyname("vm.swap_info", sw, &sz, NULL, 0) != 0) {
        free(sw);
        return -1;
    }
    
    QFileInfo kernelPath(deviceNode);
    QString canonicalPath = kernelPath.canonicalFilePath();
    
    qint64 used = -1;
    for (int i = 0; i < nswap; i++) {
        char *name = ::devname(sw[i].xsw_dev, S_IFCHR);
        if (name) {
            QString devName = QString::fromLocal8Bit(name);
            if (!devName.startsWith(QLatin1String("/dev/")))
                devName.prepend(QLatin1String("/dev/"));

            if (devName == canonicalPath) {
                used = (qint64)sw[i].xsw_used * getpagesize();
                break;
            }
        }
    }
    free(sw);
    return used;
#else
    QFileInfo kernelPath(deviceNode);
    ExternalCommand cmd(QStringLiteral("swapctl"), { QStringLiteral("-l") });

    if (cmd.run(-1) && cmd.exitCode() == 0) {
        QByteArray data = cmd.rawOutput();

        /* parse swapctl output
         * Device:       1024-blocks     Used:
         * /dev/ada0p3     2097152         0
         */
        QTextStream in(&data);
        while (!in.atEnd()) {
            QStringList line = in.readLine().split(QRegularExpression(QStringLiteral("\\s+")));
            if (line[0] == kernelPath.canonicalFilePath()) {
                return line[1].toLongLong() * 1024;
            }
        }
    }
    return -1;
#endif
}
}
