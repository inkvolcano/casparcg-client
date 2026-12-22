#pragma once

#include "Shared.h"

#include "LayerTakes.h"

#include <QtCore/QObject>
#include <QtCore/QStringList>

class QObject;
class QTcpSocket;
class QTimer;
class QTextDecoder;

class CASPAR_EXPORT AmcpDevice : public QObject
{
    Q_OBJECT

    public:
        explicit AmcpDevice(const QString& address, int port, QObject* parent = 0);
        virtual ~AmcpDevice();

        void disconnectDevice();

        void setDisableCommands(bool disable);

        bool isConnected() const;
        int getPort() const;
        const QString& getAddress() const;

        // This machine's address on the connection to the server: the one the
        // server can reach the client on. Empty while not connected.
        QString localAddress() const;

        Q_SLOT void connectDevice();

        // The server's clip on a layer has remaining seconds to go: what an AutoPlay
        // item that waits behind it needs to know (see LayerTakes.h).
        void clipRemaining(int channel, int videolayer, double remaining, bool looping);

        // The server is about to draw the next frame of a channel, with this loaded behind
        // its layers (see LayerTakes.h). address is where the report came from; one from
        // another server is ignored.
        void frameReport(const QString& address, int channel, const QMap<int, QString>& behind);

        // A command was written to the server - only when it really was: not while
        // disconnected, and not while commands are disabled. The as-run log listens
        // here, because every route that puts something on air ends in one.
        Q_SIGNAL void messageWritten(const QString& message);

    protected:
        // The AMCP code of the reply being parsed. Beside response and command,
        // which subclasses already read, because a subclass that can see what the
        // server said should be able to see whether the server refused.
        int code = 0;

        enum class AmcpDeviceCommand
        {
            NONE,
            CONNECTIONSTATE,
            LOAD,
            LOADBG,
            PLAY,
            STOP,
            CG,
            CLS,
            CINF,
            VERSION,
            TLS,
            INFO,
            INFOSYSTEM,
            DATALIST,
            DATARETRIEVE,
            CLEAR,
            SET,
            MIXER,
            CALL,
            REMOVE,
            ADD,
            SWAP,
            STATUS,
            ERROR,
            THUMBNAILLIST,
            THUMBNAILRETRIEVE
        };

        QTcpSocket* socket = nullptr;
        AmcpDeviceCommand command = AmcpDeviceCommand::NONE;

        QList<QString> response;

        virtual void sendNotification() = 0;

        void resetDevice();
        void writeMessage(const QString& message);

    private:
        // Collects what an item sends while it is played, for LayerTakes.
        friend class LayerTake;
        void beginTake();
        void endTake(int channel, int videolayer);

        LayerTakes takes;
        QTimer* takesTimer = nullptr;
        bool taking = false;
        QStringList taken;

        void send(const QStringList& messages);
        void scheduleTakes();

        enum class AmcpDeviceParserState
        {
            ExpectingHeader,
            ExpectingOneline,
            ExpectingTwoline,
            ExpectingMultiline
        };

        QString address;

        int port = 0;

        QTimer* reconnectTimer = nullptr;
        void scheduleReconnect();

        bool connected = false;
        bool disableCommands = false;

        QString fragments;

        QTextDecoder* decoder = nullptr;

        AmcpDeviceParserState state = AmcpDeviceParserState::ExpectingHeader;

        void parseLine(const QString& line);
        void parseHeader(const QString& line);
        void parseOneline(const QString& line);
        void parseTwoline(const QString& line);
        void parseMultiline(const QString& line);

        AmcpDeviceCommand translateCommand(const QString& command);

        Q_SLOT void readMessage();
        Q_SLOT void setConnected();
        Q_SLOT void setDisconnected();
};

// An item is played on a layer of a device, for as long as this lives: put it ahead of
// the item's mixer settings, its content and its entrance.
class CASPAR_EXPORT LayerTake
{
    public:
        explicit LayerTake(AmcpDevice& device, int channel, int videolayer)
            : device(device), channel(channel), videolayer(videolayer)
        {
            this->device.beginTake();
        }

        ~LayerTake()
        {
            this->device.endTake(this->channel, this->videolayer);
        }

        LayerTake(const LayerTake&) = delete;
        LayerTake& operator=(const LayerTake&) = delete;

    private:
        AmcpDevice& device;
        int channel = 0;
        int videolayer = 0;
};
