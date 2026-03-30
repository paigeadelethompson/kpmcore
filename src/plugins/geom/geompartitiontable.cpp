/*
    SPDX-FileCopyrightText: 2023 Er2 <er2@dismail.de>

    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "plugins/geom/geompartitiontable.h"
#include "plugins/geom/geombackend.h"

#include "core/partition.h"
#include "core/device.h"

#include "fs/filesystem.h"

#include "util/report.h"

#include <KLocalizedString>

#include <libgeom.h>

// Helper to issue gctl requests to avoid calling gpart
static bool issueGpartCommand(Report& report, const char* verb, const QString& deviceNode, const QMap<QString, QVariant>& args)
{
    struct gctl_req *req = gctl_get_handle();
    gctl_ro_param(req, "class", -1, "PART");
    gctl_ro_param(req, "verb", -1, verb);

    // deviceNode should be just the geom name, e.g., "ada0"
    QString geomName = deviceNode;
    if (geomName.startsWith(QLatin1String("/dev/")))
        geomName.remove(0, 5);
    
    QByteArray geomNameBA = geomName.toLocal8Bit();
    gctl_ro_param(req, "arg0", -1, geomNameBA.constData());

    // Keep track of storage to ensure pointers stay valid
    QList<QByteArray> byteArrays;
    QList<off_t> offValues;
    QList<int> intValues;

    for (auto it = args.begin(); it != args.end(); ++it) {
        byteArrays << it.key().toLocal8Bit();
        const char* name = byteArrays.last().constData();
        
        if (it.value().metaType().id() == QMetaType::QString) {
            byteArrays << it.value().toString().toLocal8Bit();
            gctl_ro_param(req, name, -1, byteArrays.last().constData());
        } else if (it.key() == QLatin1String("start") || it.key() == QLatin1String("size")) {
            offValues << static_cast<off_t>(it.value().toLongLong());
            gctl_ro_param(req, name, sizeof(off_t), &offValues.last());
        } else if (it.key() == QLatin1String("index")) {
            intValues << it.value().toInt();
            gctl_ro_param(req, name, sizeof(int), &intValues.last());
        } else {
            byteArrays << it.value().toString().toLocal8Bit();
            gctl_ro_param(req, name, -1, byteArrays.last().constData());
        }
    }

    const char *errstr = gctl_issue(req);
    if (errstr != nullptr && errstr[0] != '\0') {
        report.line() << xi18nc("@info:status", "Geom error: %1", QString::fromLocal8Bit(errstr));
        gctl_free(req);
        return false;
    }

    gctl_free(req);
    return true;
}

GeomPartitionTable::GeomPartitionTable(const Device *d) :
    CoreBackendPartitionTable(),
    m_device(d)
{
}

GeomPartitionTable::~GeomPartitionTable()
{
}

bool GeomPartitionTable::open()
{
    return true;
}


bool GeomPartitionTable::commit(quint32)
{
    // Nothing to do?

    return true;
}

static struct {
    FileSystem::Type type;
    QLatin1String partitionType;
} typemap[] = {
    { FileSystem::Type::Btrfs, QLatin1String("linux-data") },
    { FileSystem::Type::Ext2, QLatin1String("linux-data") },
    { FileSystem::Type::Ext3, QLatin1String("linux-data") },
    { FileSystem::Type::Ext4, QLatin1String("linux-data") },
    { FileSystem::Type::LinuxSwap, QLatin1String("linux-swap") },
    { FileSystem::Type::FreeBSDSwap, QLatin1String("freebsd-swap") },
    { FileSystem::Type::Fat12, QLatin1String("fat16") },
    { FileSystem::Type::Fat16, QLatin1String("fat16") },
    { FileSystem::Type::Fat32, QLatin1String("fat32") },
    { FileSystem::Type::Nilfs2, QLatin1String("linux-data") },
    { FileSystem::Type::Ntfs, QLatin1String("ms-basic-data") },
    { FileSystem::Type::Exfat, QLatin1String("ms-basic-data") },
    { FileSystem::Type::ReiserFS, QLatin1String("linux-data") },
    { FileSystem::Type::Reiser4, QLatin1String("linux-data") },
    { FileSystem::Type::Xfs, QLatin1String("linux-data") },
    { FileSystem::Type::Jfs, QLatin1String("linux-data") },
    { FileSystem::Type::Hfs, QLatin1String("apple-hfs") },
    { FileSystem::Type::HfsPlus, QLatin1String("apple-hfs") },
    { FileSystem::Type::Apfs, QLatin1String("apple-apfs") },
    { FileSystem::Type::Ufs, QLatin1String("freebsd-ufs") },
    { FileSystem::Type::Udf, QLatin1String("ms-basic-data") },
    { FileSystem::Type::Zfs, QLatin1String("freebsd-zfs") },
    { FileSystem::Type::Unformatted, QLatin1String("!0") } // FIXME: Doesn't work
};
static QLatin1String getPartitionType(FileSystem::Type t)
{
    for (const auto& elem : typemap) {
        if (elem.type == t)
            return elem.partitionType;
    }

    return QLatin1String();
}

QString GeomPartitionTable::createPartition(Report& report, const Partition& partition)
{
    if ( !(partition.roles().has(PartitionRole::Extended) || partition.roles().has(PartitionRole::Logical) || partition.roles().has(PartitionRole::Primary) ) ) {
        report.line() << xi18nc("@info:progress", "Unknown partition role for new partition <filename>%1</filename> (roles: %2)", partition.deviceNode(), partition.roles().toString());
        return QString();
    }

    bool isEBR = partition.roles().has(PartitionRole::Extended);
    QLatin1String type = isEBR ? QLatin1String("ebr") : getPartitionType(partition.fileSystem().type());

    QMap<QString, QVariant> args;
    args[QStringLiteral("start")] = (qint64)partition.firstSector();
    args[QStringLiteral("size")] = (qint64)partition.length();
    args[QStringLiteral("type")] = QString(type);

    if (issueGpartCommand(report, "add", m_device->deviceNode(), args)) {
        return partition.deviceNode(); 
    }

    return QString();
}

bool GeomPartitionTable::deletePartition(Report& report, const Partition& partition)
{
    QMap<QString, QVariant> args;
    args[QStringLiteral("index")] = static_cast<int>(partition.number());

    return issueGpartCommand(report, "delete", m_device->deviceNode(), args);
}

bool GeomPartitionTable::updateGeometry(Report& report, const Partition& partition, qint64 sectorStart, qint64 sectorEnd)
{
    QMap<QString, QVariant> delArgs;
    delArgs[QStringLiteral("index")] = static_cast<int>(partition.number());

    if (!issueGpartCommand(report, "delete", m_device->deviceNode(), delArgs))
        return false;

    bool isEBR = partition.roles().has(PartitionRole::Extended);
    QLatin1String type = isEBR ? QLatin1String("ebr") : getPartitionType(partition.fileSystem().type());

    QMap<QString, QVariant> addArgs;
    addArgs[QStringLiteral("start")] = (qint64)sectorStart;
    addArgs[QStringLiteral("size")] = (qint64)(sectorEnd - sectorStart + 1);
    addArgs[QStringLiteral("type")] = QString(type);
    addArgs[QStringLiteral("index")] = static_cast<int>(partition.number());

    return issueGpartCommand(report, "add", m_device->deviceNode(), addArgs);
}

bool GeomPartitionTable::clobberFileSystem(Report&, const Partition&)
{
    return true;
}

bool GeomPartitionTable::resizeFileSystem(Report& report, const Partition& partition, qint64 newLength)
{
    QMap<QString, QVariant> args;
    args[QStringLiteral("index")] = static_cast<int>(partition.number());
    args[QStringLiteral("size")] = (qint64)newLength;

    return issueGpartCommand(report, "resize", m_device->deviceNode(), args);
}

FileSystem::Type GeomPartitionTable::detectFileSystemBySector(Report&, const Device&, qint64)
{
    return FileSystem::Type::Unknown;
}

bool GeomPartitionTable::setPartitionSystemType(Report& report, const Partition& partition)
{
    QString partitionType = partition.type();
    if (partitionType.isEmpty()) {
        partitionType = getPartitionType(partition.fileSystem().type());
    }
    if (partitionType.isEmpty())
        return true;

    QMap<QString, QVariant> args;
    args[QStringLiteral("index")] = static_cast<int>(partition.number());
    args[QStringLiteral("type")] = partitionType;

    return issueGpartCommand(report, "modify", m_device->deviceNode(), args);
}

bool GeomPartitionTable::setPartitionLabel(Report& report, const Partition& partition, const QString& label)
{
    QMap<QString, QVariant> args;
    args[QStringLiteral("index")] = static_cast<int>(partition.number());
    args[QStringLiteral("label")] = label;

    return issueGpartCommand(report, "modify", m_device->deviceNode(), args);
}

QString GeomPartitionTable::getPartitionUUID(Report&, const Partition&)
{
    // This should be in backend?
    return QString();
}

bool GeomPartitionTable::setPartitionUUID(Report&, const Partition&, const QString&)
{
    // Currently we can't do it
    return true;
}

bool GeomPartitionTable::setPartitionAttributes(Report& report, const Partition& partition, quint64 attrs)
{
    Q_UNUSED(report)
    Q_UNUSED(partition)
    Q_UNUSED(attrs)

    return true;
}

bool GeomPartitionTable::setFlag(Report& report, const Partition& partition, PartitionTable::Flag partitionManagerFlag, bool state)
{
    Q_UNUSED(report)
    Q_UNUSED(partition)
    Q_UNUSED(partitionManagerFlag)
    Q_UNUSED(state)

    return true;
}
