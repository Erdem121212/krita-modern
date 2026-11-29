/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_LIVE_SESSION_MANAGER_H
#define KIS_LIVE_SESSION_MANAGER_H

#include <QObject>
#include <QPointF>
#include <QColor>
#include <QHash>
#include <QPointer>
#include <QVector>
#include <QElapsedTimer>
#include <kritaui_export.h>
#include "canvas/kis_canvas_decoration.h"

class QTcpSocket;
class QProcess;
class KisViewManager;
class KisView;

struct KisLivePeerState
{
    QString userId;
    QString name;
    QPointF cursorPos;
    QPointF lastPenPos;
    bool isPen {false};
    bool insideCanvas {false};
    bool hasPenPos {false};
};

class KRITAUI_EXPORT KisLiveSessionManager : public QObject
{
    Q_OBJECT
public:
    static KisLiveSessionManager *instance();

    bool isConnected() const;
    QString roomCode() const { return m_roomCode; }
    QString userId() const { return m_userId; }
    QString userName() const { return m_userName; }
    QList<KisLivePeerState> peers() const { return m_peers.values(); }

    void connectToRoom(const QString &host, quint16 port, const QString &roomCode, const QString &userName);
    void disconnectFromRoom();
    bool startLocalServer(quint16 port = 24860);

    void setActiveViewManager(KisViewManager *vm);
    void sendCursorState(const QPointF &docPos, bool isPen, bool insideCanvas);
    void sendStrokeSegment(const QPointF &fromDoc, const QPointF &toDoc, const QColor &color, qreal size);

    void showLiveDialog(QWidget *parent, KisViewManager *vm);

Q_SIGNALS:
    void connectionStateChanged(bool connected);
    void peersUpdated();
    void statusMessage(const QString &msg);

private Q_SLOTS:
    void onReadyRead();
    void onDisconnected();

private:
    explicit KisLiveSessionManager(QObject *parent = nullptr);
    void handleMessage(const QJsonObject &obj);
    void sendJson(const QJsonObject &obj);

    QTcpSocket *m_socket {nullptr};
    QProcess *m_localServer {nullptr};
    QPointer<KisViewManager> m_viewManager;
    QByteArray m_readBuffer;
    QString m_userId;
    QString m_userName;
    QString m_roomCode;
    QHash<QString, KisLivePeerState> m_peers;
    QElapsedTimer m_cursorThrottle;
};

class KRITAUI_EXPORT KisLiveCanvasDecoration : public KisCanvasDecoration
{
    Q_OBJECT
public:
    explicit KisLiveCanvasDecoration(QPointer<KisView> parent);
    ~KisLiveCanvasDecoration() override = default;

protected:
    void drawDecoration(QPainter &gc, const QRectF &updateArea, const KisCoordinatesConverter *converter, KisCanvas2 *canvas) override;
};

#endif // KIS_LIVE_SESSION_MANAGER_H
