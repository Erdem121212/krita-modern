/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Draworever Live — Lightweight Room Relay Server
 */

#include <QCoreApplication>
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QTextStream>

class LiveRelayServer : public QTcpServer
{
public:
    explicit LiveRelayServer(QObject *parent = nullptr) : QTcpServer(parent) {}

protected:
    void incomingConnection(qintptr socketDescriptor) override
    {
        QTcpSocket *sock = new QTcpSocket(this);
        if (!sock->setSocketDescriptor(socketDescriptor)) {
            sock->deleteLater();
            return;
        }
        m_buffers[sock] = QByteArray();

        connect(sock, &QTcpSocket::readyRead, this, [this, sock]() {
            m_buffers[sock].append(sock->readAll());
            while (true) {
                int nl = m_buffers[sock].indexOf('\n');
                if (nl < 0) break;
                QByteArray line = m_buffers[sock].left(nl).trimmed();
                m_buffers[sock].remove(0, nl + 1);
                if (line.isEmpty()) continue;

                QJsonDocument doc = QJsonDocument::fromJson(line);
                if (!doc.isObject()) continue;
                QJsonObject obj = doc.object();
                const QString type = obj.value(QStringLiteral("type")).toString();
                const QString room = obj.value(QStringLiteral("room")).toString();
                if (type == QLatin1String("join") && !room.isEmpty()) {
                    const QString oldRoom = m_clientRoom.value(sock);
                    if (!oldRoom.isEmpty()) {
                        m_rooms[oldRoom].remove(sock);
                    }
                    m_clientRoom[sock] = room;
                    m_rooms[room].insert(sock);
                }

                const QString targetRoom = !room.isEmpty() ? room : m_clientRoom.value(sock);
                if (!targetRoom.isEmpty()) {
                    QByteArray payload = line + '\n';
                    for (QTcpSocket *peer : qAsConst(m_rooms[targetRoom])) {
                        if (peer != sock && peer->state() == QAbstractSocket::ConnectedState) {
                            peer->write(payload);
                        }
                    }
                }
            }
        });

        connect(sock, &QTcpSocket::disconnected, this, [this, sock]() {
            const QString room = m_clientRoom.take(sock);
            if (!room.isEmpty()) {
                m_rooms[room].remove(sock);
                if (m_rooms[room].isEmpty()) {
                    m_rooms.remove(room);
                }
            }
            m_buffers.remove(sock);
            sock->deleteLater();
        });
    }

private:
    QHash<QTcpSocket*, QByteArray> m_buffers;
    QHash<QTcpSocket*, QString> m_clientRoom;
    QHash<QString, QSet<QTcpSocket*>> m_rooms;
};

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    quint16 port = 24860;
    if (argc > 1) {
        bool ok = false;
        quint16 p = QString::fromLocal8Bit(argv[1]).toUShort(&ok);
        if (ok && p > 0) port = p;
    }

    LiveRelayServer server;
    if (!server.listen(QHostAddress::Any, port)) {
        QTextStream(stderr) << "Failed to bind port " << port << ": " << server.errorString() << "\n";
        return 1;
    }
    QTextStream(stdout) << "Draworever Live Relay listening on port " << port << "\n";
    return app.exec();
}
