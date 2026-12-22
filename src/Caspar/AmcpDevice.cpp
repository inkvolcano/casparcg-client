#include "AmcpDevice.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QStringList>
#include <QtCore/QThread>
#include <QtCore5Compat/QTextCodec>
#include <QtCore/QTimer>

#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpSocket>

AmcpDevice::AmcpDevice(const QString& address, int port, QObject* parent)
    : QObject(parent), address(address), port(port)
{
    this->socket = new QTcpSocket(this);

    this->decoder = new QTextDecoder(QTextCodec::codecForName("UTF-8"));

    QObject::connect(this->socket, SIGNAL(readyRead()), this, SLOT(readMessage()));
    QObject::connect(this->socket, SIGNAL(connected()), this, SLOT(setConnected()));
    QObject::connect(this->socket, SIGNAL(disconnected()), this, SLOT(setDisconnected()));
}

AmcpDevice::~AmcpDevice()
{
    delete this->decoder;
}

void AmcpDevice::connectDevice()
{
    if (this->connected)
        return;

    // Only when the socket is idle. Told to connect while a previous attempt is
    // still looking up or connecting, Qt refuses and warns - once every five
    // seconds, for as long as the far end does not answer. The timer re-arms
    // either way, so a device that never answers keeps being tried.
    if (this->socket->state() == QAbstractSocket::UnconnectedState)
        this->socket->connectToHost(this->address, this->port);

    scheduleReconnect();
}

void AmcpDevice::scheduleReconnect()
{
    // One pending retry at most. Every connectDevice and every disconnect used to
    // start its own five-second chain with QTimer::singleShot, and a chain only
    // ends when the device connects - so each Connect or Start pressed while a
    // server was down added another chain trying in parallel.
    if (this->reconnectTimer == nullptr)
    {
        this->reconnectTimer = new QTimer(this);
        this->reconnectTimer->setSingleShot(true);
        this->reconnectTimer->setInterval(5000);
        QObject::connect(this->reconnectTimer, SIGNAL(timeout()), this, SLOT(connectDevice()));
    }

    if (!this->reconnectTimer->isActive())
        this->reconnectTimer->start();
}

void AmcpDevice::disconnectDevice()
{
    this->socket->blockSignals(true);
    this->socket->disconnectFromHost();
    this->socket->blockSignals(false);

    this->connected = false;
    this->command = AmcpDeviceCommand::CONNECTIONSTATE;

    sendNotification();
}

void AmcpDevice::setConnected()
{
    this->connected = true;
    this->command = AmcpDeviceCommand::CONNECTIONSTATE;

    sendNotification();
}

void AmcpDevice::setDisconnected()
{
    this->connected = false;
    this->command = AmcpDeviceCommand::CONNECTIONSTATE;

    sendNotification();

    scheduleReconnect();
}

void AmcpDevice::setDisableCommands(bool disable)
{
    this->disableCommands = disable;
}

bool AmcpDevice::isConnected() const
{
    return this->connected;
}

QString AmcpDevice::localAddress() const
{
    if (this->socket == nullptr || !this->connected)
        return QString();
    return this->socket->localAddress().toString();
}

int AmcpDevice::getPort() const
{
    return this->port;
}

const QString& AmcpDevice::getAddress() const
{
    return this->address;
}

// Milliseconds on the clock the timers run on.
static qint64 nowMs()
{
    return QDeadlineTimer::current(Qt::PreciseTimer).deadline();
}

void AmcpDevice::writeMessage(const QString& message)
{
    if (this->taking)
        this->taken.append(message);
    else
    {
        send(this->takes.pass(message));
        scheduleTakes();
    }
}

void AmcpDevice::beginTake()
{
    this->taking = true;
    this->taken.clear();
}

void AmcpDevice::endTake(int channel, int videolayer)
{
    this->taking = false;
    send(this->takes.play(channel, videolayer, this->taken, nowMs()));
    scheduleTakes();
}

void AmcpDevice::clipRemaining(int channel, int videolayer, double remaining, bool looping)
{
    this->takes.clip(channel, videolayer, static_cast<qint64>(qMax(remaining, 0.0) * 1000.0), looping, nowMs());
    scheduleTakes();
}

void AmcpDevice::frameReport(const QString& address, int channel, const QMap<int, QString>& behind)
{
    // The connection knows the server's address without a lookup.
    const QHostAddress peer = this->socket->peerAddress();
    if (!this->connected || !peer.isEqual(QHostAddress(address), QHostAddress::TolerantConversion))
        return;

    send(this->takes.report(channel, behind, nowMs()));
    scheduleTakes();
}

void AmcpDevice::scheduleTakes()
{
    if (this->takesTimer == nullptr)
    {
        this->takesTimer = new QTimer(this);
        this->takesTimer->setSingleShot(true);
        this->takesTimer->setTimerType(Qt::PreciseTimer);
        QObject::connect(this->takesTimer, &QTimer::timeout, this, [this]() {
            send(this->takes.poll(nowMs()));
            scheduleTakes();
        });
    }

    const std::optional<qint64> next = this->takes.nextDeadline();
    if (next.has_value())
        this->takesTimer->start(static_cast<int>(qMax<qint64>(next.value() - nowMs(), 0)));
    else
        this->takesTimer->stop();
}

void AmcpDevice::send(const QStringList& messages)
{
    if (!this->connected || this->disableCommands)
        return;

    foreach (const QString& message, messages)
    {
        this->socket->write(QString("%1\r\n").arg(message.trimmed()).toUtf8());
    }
    // In one go: what belongs together should reach the server within one frame.
    this->socket->flush();

    foreach (const QString& message, messages)
    {
        emit messageWritten(message);

        qDebug("Sent message to %s:%d: %s\\r\\n", qPrintable(this->address), this->port, qPrintable(message.trimmed()));
    }
}

void AmcpDevice::readMessage()
{
    while (this->socket->bytesAvailable())
    {
        this->fragments += this->decoder->toUnicode(this->socket->readAll());

        int position;
        while ((position = this->fragments.indexOf("\r\n")) != -1)
        {
            QString line = this->fragments.left(position);
            this->fragments.remove(0, position + 2);

            parseLine(line);
        }
    }
}

AmcpDevice::AmcpDeviceCommand AmcpDevice::translateCommand(const QString& command)
{
    if (command == "LOAD") return AmcpDeviceCommand::LOAD;
    else if (command == "LOADBG") return AmcpDeviceCommand::LOADBG;
    else if (command == "PLAY") return AmcpDeviceCommand::PLAY;
    else if (command == "STOP") return AmcpDeviceCommand::STOP;
    else if (command == "CG") return AmcpDeviceCommand::CG;
    else if (command == "CLS") return AmcpDeviceCommand::CLS;
    else if (command == "CINF") return AmcpDeviceCommand::CINF;
    else if (command == "VERSION") return AmcpDeviceCommand::VERSION;
    else if (command == "TLS") return AmcpDeviceCommand::TLS;
    else if (command == "INFO") return AmcpDeviceCommand::INFO;
    else if (command == "INFO SYSTEM") return AmcpDeviceCommand::INFOSYSTEM;
    else if (command == "DATA LIST") return AmcpDeviceCommand::DATALIST;
    else if (command == "DATA RETRIEVE") return AmcpDeviceCommand::DATARETRIEVE;
    else if (command == "CLEAR") return AmcpDeviceCommand::CLEAR;
    else if (command == "SET") return AmcpDeviceCommand::SET;
    else if (command == "MIXER") return AmcpDeviceCommand::MIXER;
    else if (command == "CALL") return AmcpDeviceCommand::CALL;
    else if (command == "REMOVE") return AmcpDeviceCommand::REMOVE;
    else if (command == "ADD") return AmcpDeviceCommand::ADD;
    else if (command == "SWAP") return AmcpDeviceCommand::SWAP;
    else if (command == "STATUS") return AmcpDeviceCommand::STATUS;
    else if (command == "ERROR") return AmcpDeviceCommand::ERROR;
    else if (command == "THUMBNAIL LIST") return AmcpDeviceCommand::THUMBNAILLIST;
    else if (command == "THUMBNAIL RETRIEVE") return AmcpDeviceCommand::THUMBNAILRETRIEVE;

    return AmcpDeviceCommand::NONE;
}

void AmcpDevice::parseLine(const QString& line)
{
    switch (this->state)
    {
        case AmcpDeviceParserState::ExpectingHeader:
            parseHeader(line);
            break;
        case AmcpDeviceParserState::ExpectingOneline:
            parseOneline(line);
            break;
        case AmcpDeviceParserState::ExpectingTwoline:
            parseTwoline(line);
            break;
        case AmcpDeviceParserState::ExpectingMultiline:
            parseMultiline(line);
            break;
        default:
            break;
    }
}

void AmcpDevice::parseHeader(const QString& line)
{
    if (line.length() == 0)
        return;

    QStringList tokens = line.split(" ");

    this->code = tokens.at(0).toInt();
    switch (this->code)
    {
        case 200: // The command has been executed and several lines of data are being returned.
            this->state = AmcpDeviceParserState::ExpectingMultiline;
            break;
        case 201: // The command has been executed and a line of data is being returned.
        case 400: // Command not understood.
            this->state = AmcpDeviceParserState::ExpectingTwoline;
            break;
        default:
            // Everything else, which includes every failure the server can report.
            //
            // The command was not being read out of these, so a failed reply arrived
            // labelled as no command at all and every handler ignored it. A server
            // that answers "501 CLS FAILED" - its own scan of the media folder broke,
            // which a stale _media cache is enough to cause - therefore produced an
            // empty Library and not one word about why.
            //
            // Named here so the failure can be attributed to the thing that failed.
            if (tokens.count() > 1)
                this->command = translateCommand(tokens.at(1));

            parseOneline(line);
            return;
    }

    this->command = translateCommand(tokens.at(1));
    if (tokens.count() > 3)
        this->command = translateCommand(QString("%1 %2").arg(tokens.at(1)).arg(tokens.at(2)));

    this->response.append(line);
}

void AmcpDevice::parseOneline(const QString& line)
{
    AmcpDevice::response.append(line);

    sendNotification();
}

void AmcpDevice::parseTwoline(const QString& line)
{
    AmcpDevice::response.append(line);

    if (AmcpDevice::response.count() == 2)
        sendNotification();
}

void AmcpDevice::parseMultiline(const QString& line)
{
    if (line.length() == 0)
        sendNotification();
    else
        AmcpDevice::response.append(line);
}

void AmcpDevice::resetDevice()
{
    this->code = 0;
    this->response.clear();
    this->command = AmcpDeviceCommand::NONE;
    this->state = AmcpDeviceParserState::ExpectingHeader;
}
