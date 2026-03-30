/*
    SPDX-FileCopyrightText: 2023 Er2 <er2@dismail.de>

    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "plugins/geom/geomdevice.h"
#include "plugins/geom/geompartitiontable.h"

#include "core/partitiontable.h"
#include "util/report.h"
#include <KLocalizedString>
#include <libgeom.h>

// Helper to issue gctl requests to avoid calling gpart
static bool issueGpartCommand(Report& report, const char* verb, const QString& deviceNode, const QMap<QString, QVariant>& args = {})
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

    for (auto it = args.begin(); it != args.end(); ++it) {
        byteArrays << it.key().toLocal8Bit();
        const char* name = byteArrays.last().constData();
        
        if (it.value().metaType().id() == QMetaType::QString) {
            byteArrays << it.value().toString().toLocal8Bit();
            gctl_ro_param(req, name, -1, byteArrays.last().constData());
        } else if (it.value().metaType().id() == QMetaType::Bool) {
            // Bool params in gctl often don't need a value, just the presence
            if (it.value().toBool())
                gctl_ro_param(req, name, -1, "");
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

GeomDevice::GeomDevice(const Device& d) :
    CoreBackendDevice(d.deviceNode()),
    m_device(&d)
{
}

bool GeomDevice::open()
{
    return true;
}

bool GeomDevice::openExclusive()
{
    setExclusive(true);

    return true;
}

bool GeomDevice::close()
{
    if (isExclusive())
        setExclusive(false);

    openPartitionTable()->commit();

    return true;
}

std::unique_ptr<CoreBackendPartitionTable> GeomDevice::openPartitionTable()
{
    return std::make_unique<GeomPartitionTable>(m_device);
}

bool GeomDevice::createPartitionTable(Report& report, const PartitionTable& ptable)
{
    QString tableType = ptable.type() == PartitionTable::msdos
                      ? QStringLiteral("mbr")
                      : ptable.typeName();

    QMap<QString, QVariant> destroyArgs;
    destroyArgs[QStringLiteral("force")] = true;

    QMap<QString, QVariant> createArgs;
    createArgs[QStringLiteral("scheme")] = tableType;

    // We use "force" on destroy to match "-F" in gpart destroy
    return (issueGpartCommand(report, "destroy", m_device->deviceNode(), destroyArgs) || true) &&
            issueGpartCommand(report, "create", m_device->deviceNode(), createArgs);
}
