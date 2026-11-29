/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisLiveSessionManager.h"

#include <QTcpSocket>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUuid>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QFile>
#include <QPainter>
#include <QPainterPath>
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QPushButton>
#include <QLabel>
#include <QListWidget>
#include <cmath>

#include <KisViewManager.h>
#include <KisView.h>
#include <kis_coordinates_converter.h>
#include <kis_canvas2.h>
#include <kis_image.h>
#include <kis_node.h>
#include <kis_paint_device.h>
#include <kis_painter.h>
#include <kis_transaction.h>
#include <KoColor.h>

KisLiveSessionManager *KisLiveSessionManager::instance()
{
    static KisLiveSessionManager s_instance;
    return &s_instance;
}

KisLiveSessionManager::KisLiveSessionManager(QObject *parent)
    : QObject(parent)
    , m_socket(new QTcpSocket(this))
    , m_userId(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8))
    , m_userName(QStringLiteral("Artist"))
{
    m_cursorThrottle.start();
    connect(m_socket, &QTcpSocket::readyRead, this, &KisLiveSessionManager::onReadyRead);
    connect(m_socket, &QTcpSocket::disconnected, this, &KisLiveSessionManager::onDisconnected);
    connect(m_socket, &QTcpSocket::connected, this, [this]() {
        QJsonObject join;
        join[QStringLiteral("type")] = QStringLiteral("join");
        join[QStringLiteral("room")] = m_roomCode;
        join[QStringLiteral("userId")] = m_userId;
        join[QStringLiteral("name")] = m_userName;
        sendJson(join);
        Q_EMIT connectionStateChanged(true);
        Q_EMIT statusMessage(QStringLiteral("Connected to room %1").arg(m_roomCode));
    });
}

bool KisLiveSessionManager::isConnected() const
{
    return m_socket && m_socket->state() == QAbstractSocket::ConnectedState;
}

void KisLiveSessionManager::setActiveViewManager(KisViewManager *vm)
{
    m_viewManager = vm;
}

void KisLiveSessionManager::connectToRoom(const QString &host, quint16 port, const QString &roomCode, const QString &userName)
{
    if (isConnected()) {
        m_socket->disconnectFromHost();
    }
    m_peers.clear();
    m_readBuffer.clear();
    m_roomCode = roomCode.trimmed();
    m_userName = userName.trimmed().isEmpty() ? QStringLiteral("Artist") : userName.trimmed();
    m_socket->connectToHost(host.trimmed(), port);
}

void KisLiveSessionManager::disconnectFromRoom()
{
    if (m_socket) {
        m_socket->disconnectFromHost();
    }
    m_peers.clear();
    Q_EMIT peersUpdated();
    Q_EMIT connectionStateChanged(false);
}

bool KisLiveSessionManager::startLocalServer(quint16 port)
{
    if (m_localServer && m_localServer->state() == QProcess::Running) {
        return true;
    }
    const QString liveExe = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                            + QStringLiteral("/live/draworever-live-server.exe");
    const QString binExe = QCoreApplication::applicationDirPath() + QStringLiteral("/draworever-live-server.exe");
    const QString exePath = QFile::exists(liveExe) ? liveExe : binExe;
    if (!QFile::exists(exePath)) {
        Q_EMIT statusMessage(QStringLiteral("Live server executable not found. Download Draworever Live first."));
        return false;
    }
    if (!m_localServer) {
        m_localServer = new QProcess(this);
    }
    m_localServer->start(exePath, {QString::number(port)});
    return m_localServer->waitForStarted(1500);
}

void KisLiveSessionManager::sendJson(const QJsonObject &obj)
{
    if (!isConnected()) return;
    QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    m_socket->write(line);
}

void KisLiveSessionManager::sendCursorState(const QPointF &docPos, bool isPen, bool insideCanvas)
{
    if (!isConnected()) return;
    if (insideCanvas && m_cursorThrottle.elapsed() < 28) return;
    m_cursorThrottle.restart();

    QJsonObject obj;
    obj[QStringLiteral("type")] = QStringLiteral("cursor");
    obj[QStringLiteral("room")] = m_roomCode;
    obj[QStringLiteral("userId")] = m_userId;
    obj[QStringLiteral("name")] = m_userName;
    obj[QStringLiteral("x")] = docPos.x();
    obj[QStringLiteral("y")] = docPos.y();
    obj[QStringLiteral("input")] = isPen ? QStringLiteral("pen") : QStringLiteral("mouse");
    obj[QStringLiteral("inside")] = insideCanvas;
    sendJson(obj);
}

void KisLiveSessionManager::sendStrokeSegment(const QPointF &fromDoc, const QPointF &toDoc, const QColor &color, qreal size)
{
    if (!isConnected()) return;
    QJsonObject obj;
    obj[QStringLiteral("type")] = QStringLiteral("stroke");
    obj[QStringLiteral("room")] = m_roomCode;
    obj[QStringLiteral("userId")] = m_userId;
    obj[QStringLiteral("x1")] = fromDoc.x();
    obj[QStringLiteral("y1")] = fromDoc.y();
    obj[QStringLiteral("x2")] = toDoc.x();
    obj[QStringLiteral("y2")] = toDoc.y();
    obj[QStringLiteral("color")] = color.name(QColor::HexArgb);
    obj[QStringLiteral("size")] = size;
    sendJson(obj);
}

void KisLiveSessionManager::onReadyRead()
{
    m_readBuffer.append(m_socket->readAll());
    while (true) {
        int nl = m_readBuffer.indexOf('\n');
        if (nl < 0) break;
        QByteArray line = m_readBuffer.left(nl).trimmed();
        m_readBuffer.remove(0, nl + 1);
        if (line.isEmpty()) continue;
        QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject()) {
            handleMessage(doc.object());
        }
    }
}

void KisLiveSessionManager::onDisconnected()
{
    m_peers.clear();
    Q_EMIT peersUpdated();
    Q_EMIT connectionStateChanged(false);
    Q_EMIT statusMessage(QStringLiteral("Disconnected"));
}

void KisLiveSessionManager::handleMessage(const QJsonObject &obj)
{
    const QString uid = obj.value(QStringLiteral("userId")).toString();
    if (uid.isEmpty() || uid == m_userId) return;
    const QString type = obj.value(QStringLiteral("type")).toString();

    if (type == QLatin1String("join")) {
        KisLivePeerState &peer = m_peers[uid];
        peer.userId = uid;
        peer.name = obj.value(QStringLiteral("name")).toString(QStringLiteral("Peer"));
        Q_EMIT peersUpdated();
    } else if (type == QLatin1String("cursor")) {
        KisLivePeerState &peer = m_peers[uid];
        peer.userId = uid;
        peer.name = obj.value(QStringLiteral("name")).toString(peer.name.isEmpty() ? QStringLiteral("Peer") : peer.name);
        const QPointF pt(obj.value(QStringLiteral("x")).toDouble(), obj.value(QStringLiteral("y")).toDouble());
        const bool isPen = obj.value(QStringLiteral("input")).toString() == QLatin1String("pen");
        const bool inside = obj.value(QStringLiteral("inside")).toBool(true);
        peer.isPen = isPen;
        peer.insideCanvas = inside;
        peer.cursorPos = pt;
        if (isPen && inside) {
            peer.lastPenPos = pt;
            peer.hasPenPos = true;
        }
        Q_EMIT peersUpdated();
    } else if (type == QLatin1String("stroke") && m_viewManager) {
        KisNodeSP node = m_viewManager->activeNode();
        KisImageWSP img = m_viewManager->image();
        if (node && node->paintDevice() && img) {
            const QPointF p1(obj.value(QStringLiteral("x1")).toDouble(), obj.value(QStringLiteral("y1")).toDouble());
            const QPointF p2(obj.value(QStringLiteral("x2")).toDouble(), obj.value(QStringLiteral("y2")).toDouble());
            const QColor col(obj.value(QStringLiteral("color")).toString(QStringLiteral("#ffffffff")));
            const qreal sz = qBound(1.0, obj.value(QStringLiteral("size")).toDouble(6.0), 200.0);

            KisPaintDeviceSP dev = node->paintDevice();
            KisPainter painter(dev);
            painter.setPaintColor(KoColor(col, dev->colorSpace()));
            painter.setAntiAliasPolygonFill(true);
            const QPointF delta = p2 - p1;
            const int steps = qMax(1, static_cast<int>(std::hypot(delta.x(), delta.y()) / qMax(1.0, sz * 0.25)));
            for (int s = 0; s <= steps; ++s) {
                const qreal t = static_cast<qreal>(s) / steps;
                const QPointF pt = p1 + delta * t;
                painter.paintEllipse(pt.x() - sz * 0.5, pt.y() - sz * 0.5, sz, sz);
            }
            const QRect dirty = QRectF(p1, p2).normalized().adjusted(-sz, -sz, sz, sz).toAlignedRect();
            img->refreshGraphAsync(node, dirty);
        }
    }
}

void KisLiveSessionManager::showLiveDialog(QWidget *parent, KisViewManager *vm)
{
    setActiveViewManager(vm);

    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("Draworever Live"));
    dlg.resize(420, 340);

    QVBoxLayout *root = new QVBoxLayout(&dlg);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(10);

    QFormLayout *form = new QFormLayout();
    QLineEdit *editName = new QLineEdit(m_userName, &dlg);
    QLineEdit *editHost = new QLineEdit(QStringLiteral("127.0.0.1"), &dlg);
    QSpinBox *spinPort = new QSpinBox(&dlg);
    spinPort->setRange(1024, 65535);
    spinPort->setValue(24860);
    QLineEdit *editRoom = new QLineEdit(m_roomCode.isEmpty() ? QStringLiteral("DRAW-1001") : m_roomCode, &dlg);

    form->addRow(QStringLiteral("Your Name:"), editName);
    form->addRow(QStringLiteral("Relay Host:"), editHost);
    form->addRow(QStringLiteral("Relay Port:"), spinPort);
    form->addRow(QStringLiteral("Room Code:"), editRoom);
    root->addLayout(form);

    QHBoxLayout *btnRow = new QHBoxLayout();
    QPushButton *btnHost = new QPushButton(QStringLiteral("Start Local Server"), &dlg);
    QPushButton *btnJoin = new QPushButton(isConnected() ? QStringLiteral("Disconnect") : QStringLiteral("Connect / Join"), &dlg);
    btnJoin->setStyleSheet(QStringLiteral("background-color: #3b82f6; color: #ffffff; border: none; border-radius: 6px; padding: 6px 14px;"));
    btnRow->addWidget(btnHost);
    btnRow->addStretch();
    btnRow->addWidget(btnJoin);
    root->addLayout(btnRow);

    QLabel *lblStatus = new QLabel(isConnected() ? QStringLiteral("Connected to %1").arg(m_roomCode) : QStringLiteral("Not connected"), &dlg);
    root->addWidget(lblStatus);

    QListWidget *peerList = new QListWidget(&dlg);
    for (const KisLivePeerState &p : qAsConst(m_peers)) {
        peerList->addItem(QStringLiteral("%1 (%2)").arg(p.name, p.isPen ? QStringLiteral("Pen") : QStringLiteral("Mouse")));
    }
    root->addWidget(peerList, 1);

    connect(btnHost, &QPushButton::clicked, &dlg, [this, spinPort, lblStatus]() {
        if (startLocalServer(static_cast<quint16>(spinPort->value()))) {
            lblStatus->setText(QStringLiteral("Local relay server running on port %1").arg(spinPort->value()));
        }
    });

    connect(btnJoin, &QPushButton::clicked, &dlg, [this, editHost, spinPort, editRoom, editName, btnJoin, lblStatus]() {
        if (isConnected()) {
            disconnectFromRoom();
            btnJoin->setText(QStringLiteral("Connect / Join"));
            lblStatus->setText(QStringLiteral("Disconnected"));
        } else {
            connectToRoom(editHost->text(), static_cast<quint16>(spinPort->value()), editRoom->text(), editName->text());
            btnJoin->setText(QStringLiteral("Disconnect"));
            lblStatus->setText(QStringLiteral("Connecting..."));
        }
    });

    connect(this, &KisLiveSessionManager::statusMessage, &dlg, [lblStatus](const QString &msg) {
        lblStatus->setText(msg);
    });
    connect(this, &KisLiveSessionManager::peersUpdated, &dlg, [this, peerList]() {
        peerList->clear();
        for (const KisLivePeerState &p : qAsConst(m_peers)) {
            peerList->addItem(QStringLiteral("%1 (%2)").arg(p.name, p.isPen ? QStringLiteral("Pen") : QStringLiteral("Mouse")));
        }
    });

    dlg.exec();
}

KisLiveCanvasDecoration::KisLiveCanvasDecoration(QPointer<KisView> parent)
    : KisCanvasDecoration(QStringLiteral("draworever_live_cursors"), parent)
{
    setPriority(100);
    setVisible(true);
    connect(KisLiveSessionManager::instance(), &KisLiveSessionManager::peersUpdated, this, [this]() {
        if (view() && view()->canvasBase()) {
            view()->canvasBase()->updateCanvas();
        }
    });
}

void KisLiveCanvasDecoration::drawDecoration(QPainter &gc, const QRectF &, const KisCoordinatesConverter *converter, KisCanvas2 *)
{
    if (!KisLiveSessionManager::instance()->isConnected() || !converter) {
        return;
    }

    const QList<KisLivePeerState> peers = KisLiveSessionManager::instance()->peers();
    if (peers.isEmpty()) return;

    gc.save();
    gc.setRenderHint(QPainter::Antialiasing, true);

    for (const KisLivePeerState &peer : peers) {
        if (!peer.isPen && peer.insideCanvas) {
            // Mouse mode: very transparent blue pointer inside canvas
            const QPointF wPos = converter->documentToWidget(peer.cursorPos);
            QPainterPath ptr;
            ptr.moveTo(wPos);
            ptr.lineTo(wPos + QPointF(0, 16));
            ptr.lineTo(wPos + QPointF(5, 12));
            ptr.lineTo(wPos + QPointF(12, 12));
            ptr.closeSubpath();

            gc.setBrush(QColor(59, 130, 246, 70));
            gc.setPen(QPen(QColor(96, 165, 250, 125), 1.5));
            gc.drawPath(ptr);

            gc.setPen(QColor(191, 219, 254, 180));
            gc.drawText(wPos + QPointF(14, 14), peer.name);
        } else if (peer.isPen && peer.hasPenPos) {
            // Pen mode: transparent red marker at last stopped pen position
            const QPointF wPos = converter->documentToWidget(peer.lastPenPos);
            gc.setBrush(QColor(239, 68, 68, 70));
            gc.setPen(QPen(QColor(239, 68, 68, 135), 2.0));
            gc.drawEllipse(wPos, 9.0, 9.0);

            gc.setBrush(QColor(239, 68, 68, 150));
            gc.setPen(Qt::NoPen);
            gc.drawEllipse(wPos, 3.0, 3.0);

            gc.setPen(QColor(254, 202, 202, 180));
            gc.drawText(wPos + QPointF(12, 5), peer.name);
        }
    }

    gc.restore();
}
