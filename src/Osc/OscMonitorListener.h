#pragma once

#include "Shared.h"
#include "LoadedBehind.h"
#include "OscThread.h"

#include <osc/OscReceivedElements.h>
#include <osc/OscPacketListener.h>
#include <ip/UdpSocket.h>

#include <QtCore/QObject>
#include <QtCore/QMap>
#include <QtCore/QVariant>
#include <QtCore/QMutex>

class OSC_EXPORT OscMonitorListener : public QObject, public osc::OscPacketListener
{
    Q_OBJECT

    public:
        explicit OscMonitorListener(QObject* parent = 0);
        ~OscMonitorListener();

        void start(int port, int batchInterval = 200);

        Q_SIGNAL void messageReceived(const QString&, const QList<QVariant>&);

        // A server is about to draw a frame, sent as its report arrives instead of with
        // the next batch. Emitted on the OSC thread.
        Q_SIGNAL void loadedBehind(const QString& address, const LoadedBehind::Channels& channels);

    protected:
        // A malformed datagram makes oscpack throw while parsing, and an exception
        // off the OSC thread is std::terminate. Caught here so one bad UDP packet
        // costs a dropped message rather than the client. See OscControlListener.
        virtual void ProcessPacket(const char* data, int size, const IpEndpointName& endpoint);
        virtual void ProcessMessage(const osc::ReceivedMessage& message, const IpEndpointName& endpoint);

    private:
        int port = 0;
        int batchInterval = 200;
        QMutex eventsMutex;
        QMap<QString, QList<QVariant>> events;
        // Of the datagram being read, on the OSC thread.
        LoadedBehind::Channels behind;
        OscThread* thread = nullptr;
        UdpSocket* socket = nullptr;
        SocketReceiveMultiplexer* multiplexer = nullptr;

        Q_SLOT void sendEventBatch();
};
