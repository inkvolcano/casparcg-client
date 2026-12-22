#include "RundownMovieWidget.h"

#include "ClipWindow.h"

#include "Global.h"

#include <QtCore/QDateTime>
#include "FrozenRules.h"
#include "../FrozenOutputs.h"

#include "DatabaseManager.h"
#include "DeviceManager.h"
#include "GpiManager.h"
#include "EventManager.h"
#include "Timecode.h"
#include "Events/ConnectionStateChangedEvent.h"
#include "Events/Rundown/AutoPlayRundownItemEvent.h"
#include "Events/Rundown/PlaybackProgressEvent.h"
#include "Utils/ItemScheduler.h"

#include <QtCore/QTimer>
#include <QtCore/QObject>
#include <QtCore/QFileInfo>

#include <QtGui/QPixmap>

#include <QtWidgets/QGraphicsOpacityEffect>

#include "RundownWidgetHelper.h"

// Settings > Frozen clip alarm, in seconds (build 314).
static qint64 frozenAfterMs()
{
    const int seconds = DatabaseManager::getInstance().getConfigurationByName("FrozenAlarmSeconds").getValue().toInt();
    return seconds > 0 ? qint64(seconds) * 1000 : FrozenRules::FROZEN_AFTER_MS;
}

RundownMovieWidget::RundownMovieWidget(const LibraryModel& model, QWidget* parent, const QString& color, bool active,
                                       bool loaded, bool paused, bool playing, bool inGroup, bool compactView)
    : QWidget(parent),
      active(active), loaded(loaded), paused(paused), playing(playing), inGroup(inGroup), compactView(compactView), color(color), model(model),
      reverseOscTime(false), sendAutoPlay(false), hasSentAutoPlay(false), useFreezeOnLoad(false), timeSubscription(NULL), clipSubscription(NULL), fpsSubscription(NULL),
      nameSubscription(NULL), pausedSubscription(NULL), loopSubscription(NULL), stopControlSubscription(NULL), playControlSubscription(NULL),
      playNowControlSubscription(NULL), loadControlSubscription(NULL), pauseControlSubscription(NULL), nextControlSubscription(NULL), updateControlSubscription(NULL),
      previewControlSubscription(NULL), clearControlSubscription(NULL), clearVideolayerControlSubscription(NULL), clearChannelControlSubscription(NULL)
{
    setupUi(this);

    this->animation = new ActiveAnimation(this->labelActiveColor);

    this->labelThumbnail->hide();
    this->widgetOscTime->setVisible(false);

    this->delayType = RundownWidgetHelper::cachedDelayType();
    this->markUsedItems = RundownWidgetHelper::cachedMarkUsedItems();
    this->useFreezeOnLoad = RundownWidgetHelper::cachedUseFreezeOnLoad();

    setThumbnail();
    setColor(this->color);
    setActive(this->active);
    setCompactView(this->compactView);

    this->command.setVideoName(this->model.getName());
    this->command.setFreezeOnLoad(this->useFreezeOnLoad);

    this->labelAutoPlay->setVisible(false);
    this->labelLoopOverlay->setVisible(false);

    this->labelGroupColor->setVisible(this->inGroup);
    this->labelGroupColor->setStyleSheet(QString("background-color: %1;").arg(Color::DEFAULT_GROUP_COLOR));

    this->labelLabel->setText(this->model.getLabel().split('/').last());
    this->labelChannel->setText(QString("%1").arg(this->command.getChannel()));
    RundownWidgetHelper::setupChannelBadge(this->frameItem, this->labelColor, this->command.getChannel(), this->command.getVideolayer());
    QLabel* bankBadge = RundownWidgetHelper::createBankBadge(this->frameItem);
    QObject::connect(&this->command, &AbstractCommand::triggerBankChanged, [this, bankBadge](int bank) {
        RundownWidgetHelper::updateBankBadge(bankBadge, bank);
        RundownWidgetHelper::configureBankOscSubscriptions(this, this, bank);
    });
    RundownWidgetHelper::updateBankBadge(bankBadge, this->command.getTriggerBank());
    RundownWidgetHelper::configureBankOscSubscriptions(this, this, this->command.getTriggerBank());
    RundownWidgetHelper::setupCloneSupport(this, this->frameItem, &this->command);

    this->frozenTimer.setSingleShot(true);
    QObject::connect(&this->frozenTimer, &QTimer::timeout, this, [this]() { checkFrozen(); });
    this->labelChannel->setVisible(false);
    this->labelVideolayer->setText(QString::fromUtf8("\xe2\xa7\x89 %1").arg(this->command.getVideolayer()));
    this->labelDelay->setText(RundownWidgetHelper::formatDelay(this->command.getDelay(), this->delayType, RundownWidgetHelper::getChannelFps(this->model.getDeviceName(), this->command.getChannel())));
    this->labelDevice->setText(QString("%1").arg(this->model.getDeviceName()));

    QObject::connect(&this->itemScheduler, SIGNAL(executePlay()), this, SLOT(executePlay()));
    QObject::connect(&this->itemScheduler, SIGNAL(executeStop()), this, SLOT(executeStop()));
    QObject::connect(&this->autoLoopController, &AutoLoopController::firePlay, this, [this]() {
        // Final gate: never re-fire if the loop was turned off or the item disabled.
        if (this->command.getDisabled() || !this->command.getAutoLoop())
        {
            this->autoLoopController.stop();
            return;
        }
        executePlay();
    });

    QObject::connect(&this->command, SIGNAL(channelChanged(int)), this, SLOT(channelChanged(int)));
    QObject::connect(&this->command, SIGNAL(videolayerChanged(int)), this, SLOT(videolayerChanged(int)));
    QObject::connect(&this->command, SIGNAL(delayChanged(int)), this, SLOT(delayChanged(int)));
    QObject::connect(&this->command, SIGNAL(allowGpiChanged(bool)), this, SLOT(allowGpiChanged(bool)));
    QObject::connect(&this->command, &AbstractCommand::disabledChanged, this, [this](bool d) { setRundownDisabled(d); });
    QObject::connect(&this->command, SIGNAL(loopChanged(bool)), this, SLOT(loopChanged(bool)));
    QObject::connect(&this->command, SIGNAL(autoPlayChanged(bool)), this, SLOT(autoPlayChanged(bool)));
    QObject::connect(&this->command, SIGNAL(autoLoopChanged(bool)), this, SLOT(autoLoopChanged(bool)));
    QObject::connect(&this->command, SIGNAL(autoLoopDelayChanged(int)), this, SLOT(autoLoopDelayChanged(int)));
    QObject::connect(&EventManager::getInstance(), &EventManager::channelCleared, this,
                     [this](const QString& deviceName, int channel, int videolayer) {
        // A Clear Output on our channel (or our exact layer) is a panic action — kill the loop.
        if (deviceName == this->model.getDeviceName() && channel == this->command.getChannel()
            && (videolayer == -1 || videolayer == this->command.getVideolayer()))
            this->autoLoopController.stop();
    });
    QObject::connect(&EventManager::getInstance(), &EventManager::stopAllAutoLoops, this,
                     [this]() { this->autoLoopController.stop(); });
    QObject::connect(&this->command, SIGNAL(remoteTriggerIdChanged(const QString&)), this, SLOT(remoteTriggerIdChanged(const QString&)));
    QObject::connect(&EventManager::getInstance(), SIGNAL(deviceChanged(const DeviceChangedEvent&)), this, SLOT(deviceChanged(const DeviceChangedEvent&)));
    QObject::connect(&EventManager::getInstance(), SIGNAL(targetChanged(const TargetChangedEvent&)), this, SLOT(targetChanged(const TargetChangedEvent&)));
    QObject::connect(&EventManager::getInstance(), SIGNAL(labelChanged(const LabelChangedEvent&)), this, SLOT(labelChanged(const LabelChangedEvent&)));
    QObject::connect(&EventManager::getInstance(), SIGNAL(videolayerChanged(const VideolayerChangedEvent&)), this, SLOT(videolayerChanged(const VideolayerChangedEvent&)));
    QObject::connect(&EventManager::getInstance(), SIGNAL(channelChanged(const ChannelChangedEvent&)), this, SLOT(channelChanged(const ChannelChangedEvent&)));

    QObject::connect(&DeviceManager::getInstance(), SIGNAL(deviceAdded(CasparDevice&)), this, SLOT(deviceAdded(CasparDevice&)));
    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL)
        QObject::connect(device.data(), SIGNAL(connectionStateChanged(CasparDevice&)), this, SLOT(deviceConnectionStateChanged(CasparDevice&)));

    QObject::connect(GpiManager::getInstance().getGpiDevice().data(), SIGNAL(connectionStateChanged(bool, GpiDevice*)), this, SLOT(gpiConnectionStateChanged(bool, GpiDevice*)));

    this->reverseOscTime = RundownWidgetHelper::cachedReverseOscTime();

    checkEmptyDevice();
    checkGpiConnection();
    checkDeviceConnection();

    queueOscSubscriptions();

    this->widgetOscTime->setStartTime(this->model.getTimecode(), this->reverseOscTime);
    {
        double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
        QString readable = RundownWidgetHelper::formatSeconds(secs);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
    }
}

void RundownMovieWidget::videolayerChanged(const VideolayerChangedEvent& event)
{
    Q_UNUSED(event);

    if (!this->selected)
        return;

    queueOscSubscriptions();
}

void RundownMovieWidget::channelChanged(const ChannelChangedEvent& event)
{
    Q_UNUSED(event);

    // This event is not for us.
    if (!this->selected)
        return;

    queueOscSubscriptions();
}

void RundownMovieWidget::labelChanged(const LabelChangedEvent& event)
{
    // This event is not for us.
    if (!this->selected)
        return;

    this->model.setLabel(event.getLabel());

    this->labelLabel->setText(this->model.getLabel().split('/').last());
}

void RundownMovieWidget::targetChanged(const TargetChangedEvent& event)
{
    // This event is not for us.
    if (!this->selected)
        return;

    this->model.setName(event.getTarget());
    this->command.setVideoName(event.getTarget());

    // The row's length is the new clip's, from the library (upstream #285); until
    // 321 it kept the old clip's until the rundown was reopened.
    const DeviceModel device = DatabaseManager::getInstance().getDeviceByName(this->model.getDeviceName());
    const QList<LibraryModel> found = DatabaseManager::getInstance().getLibraryByNameAndDeviceId(event.getTarget(), device.getId());
    setTimecode(found.isEmpty() ? QString() : found.first().getTimecode());

    setThumbnail();
}

void RundownMovieWidget::deviceChanged(const DeviceChangedEvent& event)
{
    // This event is not for us.
    if (!this->selected)
        return;

    // Should we update the device name?
    if (!event.getDeviceName().isEmpty() && event.getDeviceName() != this->model.getDeviceName())
    {
        // Disconnect connectionStateChanged() from the old device.
        const QSharedPointer<CasparDevice> oldDevice = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
        if (oldDevice != NULL)
            QObject::disconnect(oldDevice.data(), SIGNAL(connectionStateChanged(CasparDevice&)), this, SLOT(deviceConnectionStateChanged(CasparDevice&)));

        // Update the model with the new device.
        this->model.setDeviceName(event.getDeviceName());
        this->labelDevice->setText(QString("%1").arg(this->model.getDeviceName()));

        // Connect connectionStateChanged() to the new device.
        const QSharedPointer<CasparDevice> newDevice = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
        if (newDevice != NULL)
            QObject::connect(newDevice.data(), SIGNAL(connectionStateChanged(CasparDevice&)), this, SLOT(deviceConnectionStateChanged(CasparDevice&)));
    }

    checkEmptyDevice();
    checkDeviceConnection();
    queueOscSubscriptions();
}

AbstractRundownWidget* RundownMovieWidget::clone()
{
    RundownMovieWidget* widget = new RundownMovieWidget(this->model, this->parentWidget(), this->color, this->active,
                                                        this->loaded, this->paused, this->playing, this->inGroup, this->compactView);

    MovieCommand* command = dynamic_cast<MovieCommand*>(widget->getCommand());
    command->setChannel(this->command.getChannel());
    command->setVideolayer(this->command.getVideolayer());
    command->setDelay(this->command.getDelay());
    command->setDuration(this->command.getDuration());
    command->setAllowGpi(this->command.getAllowGpi());
    command->setAllowRemoteTriggering(this->command.getAllowRemoteTriggering());
    command->setRemoteTriggerId(this->command.getRemoteTriggerId());
    command->setVideoName(this->command.getVideoName());
    command->setTransition(this->command.getTransition());
    command->setTransitionDuration(this->command.getTransitionDuration());
    command->setTween(this->command.getTween());
    command->setDirection(this->command.getDirection());
    command->setLoop(this->command.getLoop());
    command->setSeek(this->command.getSeek());
    command->setLength(this->command.getLength());
    command->setFreezeOnLoad(this->command.getFreezeOnLoad());
    command->setTriggerOnNext(this->command.getTriggerOnNext());
    command->setAutoPlay(this->command.getAutoPlay());
    command->setAutoLoopDelay(this->command.getAutoLoopDelay());
    command->setAutoLoop(this->command.getAutoLoop());

    return widget;
}

void RundownMovieWidget::setCompactView(bool compactView)
{
    if (compactView)
    {
        this->labelColor->setFixedSize(RundownWidgetHelper::BADGE_WIDTH, Rundown::COMPACT_ITEM_HEIGHT);
        this->labelIcon->setFixedSize(Rundown::COMPACT_ICON_WIDTH, Rundown::COMPACT_ICON_HEIGHT);
        this->labelLoopOverlay->setFixedSize(Rundown::COMPACT_ICON_WIDTH, Rundown::COMPACT_ICON_HEIGHT);
        this->labelGpiConnected->setFixedSize(Rundown::COMPACT_ICON_WIDTH, Rundown::COMPACT_ICON_HEIGHT);
        this->labelDisconnected->setFixedSize(Rundown::COMPACT_ICON_WIDTH, Rundown::COMPACT_ICON_HEIGHT);
        this->labelThumbnail->setFixedSize(Rundown::COMPACT_THUMBNAIL_WIDTH, Rundown::COMPACT_THUMBNAIL_HEIGHT);
        this->labelAutoPlay->setFixedSize(Rundown::COMPACT_ICON_WIDTH, Rundown::COMPACT_ICON_HEIGHT);
    }
    else
    {
        this->labelColor->setFixedSize(RundownWidgetHelper::BADGE_WIDTH, Rundown::DEFAULT_ITEM_HEIGHT);
        this->labelIcon->setFixedSize(Rundown::DEFAULT_ICON_WIDTH, Rundown::DEFAULT_ICON_HEIGHT);
        this->labelLoopOverlay->setFixedSize(Rundown::DEFAULT_ICON_WIDTH, Rundown::DEFAULT_ICON_HEIGHT);
        this->labelGpiConnected->setFixedSize(Rundown::DEFAULT_ICON_WIDTH, Rundown::DEFAULT_ICON_HEIGHT);
        this->labelDisconnected->setFixedSize(Rundown::DEFAULT_ICON_WIDTH, Rundown::DEFAULT_ICON_HEIGHT);
        this->labelThumbnail->setFixedSize(Rundown::DEFAULT_THUMBNAIL_WIDTH, Rundown::DEFAULT_THUMBNAIL_HEIGHT);
        this->labelAutoPlay->setFixedSize(Rundown::DEFAULT_ICON_WIDTH, Rundown::DEFAULT_ICON_HEIGHT);
    }

    this->widgetOscTime->setCompactView(compactView);

    this->compactView = compactView;
}

void RundownMovieWidget::readProperties(boost::property_tree::wptree& pt)
{
    setColor(QString::fromStdWString(pt.get(L"color", Color::DEFAULT_TRANSPARENT_COLOR.toStdWString())));
    setTimecode(QString::fromStdWString(pt.get(L"timecode", L"")));
}

void RundownMovieWidget::writeProperties(QXmlStreamWriter& writer)
{
    writer.writeTextElement("color", this->color);
    writer.writeTextElement("timecode", this->model.getTimecode());
}

bool RundownMovieWidget::isGroup() const
{
    return false;
}

bool RundownMovieWidget::isInGroup() const
{
    return this->inGroup;
}

AbstractCommand* RundownMovieWidget::getCommand()
{
    return &this->command;
}

LibraryModel* RundownMovieWidget::getLibraryModel()
{
    return &this->model;
}

void RundownMovieWidget::setThumbnail()
{
    // The row's thumbnail label is hidden in the constructor and nothing ever
    // shows it. Loading it anyway cost a database query, a base64 and PNG decode,
    // a pixmap held for the life of the row, and - with ShowThumbnailTooltip on,
    // the default - the whole base64 image again as a tooltip on a label that can
    // never be hovered, for every movie and still in every open rundown, again
    // on every target change.
    if (this->labelThumbnail->isHidden())
        return;

    if (this->model.getType() == "AUDIO")
    {
        this->labelThumbnail->setVisible(false);
        return;
    }

    QString data = DatabaseManager::getInstance().getThumbnailByNameAndDeviceName(this->model.getName(), this->model.getDeviceName()).getData();

    /*
    QString data = DatabaseManager::getInstance().getThumbnailById(this->model.getThumbnailId()).getData();
    if (data.isEmpty())
        data = DatabaseManager::getInstance().getThumbnailByNameAndDeviceName(this->model.getName(), this->model.getDeviceName()).getData();
    */

    QImage image;
    image.loadFromData(QByteArray::fromBase64(data.toLatin1()), "PNG");
    this->labelThumbnail->setPixmap(QPixmap::fromImage(image));

    bool displayThumbnailTooltip = RundownWidgetHelper::cachedShowThumbnailTooltip();
    if (displayThumbnailTooltip)
        this->labelThumbnail->setToolTip(QString("<img src=\"data:image/png;base64,%1 \"/>").arg(data));
}

void RundownMovieWidget::setSelected(bool selected)
{
    this->selected = selected;
}

void RundownMovieWidget::setActive(bool active)
{
    this->active = active;

    this->animation->stop();

    if (this->active)
        RundownWidgetHelper::setActiveColorPalette(this->labelActiveColor, this->command.getChannel());
    else
        RundownWidgetHelper::clearActiveColorPalette(this->labelActiveColor);
}

void RundownMovieWidget::setInGroup(bool inGroup)
{
    this->inGroup = inGroup;
    this->labelGroupColor->setVisible(this->inGroup);

    if (!this->inGroup)
    {
        // Don't force-clear autoPlay when leaving group; top-level items can have autoPlay too.
    }
}

QString RundownMovieWidget::getColor() const
{
    return this->color;
}

void RundownMovieWidget::setColor(const QString& color)
{
    this->color = color;
    RundownWidgetHelper::setStyleSheetIfChanged(this, QString("#frameItem, #frameStatus { background-color: %1; }").arg(color));
}

void RundownMovieWidget::setTimecode(const QString& timecode)
{
    this->model.setTimecode(timecode);
    this->widgetOscTime->setStartTime(this->model.getTimecode(), this->reverseOscTime);
    double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
    QString readable = RundownWidgetHelper::formatSeconds(secs);
    this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
}

void RundownMovieWidget::checkEmptyDevice()
{
    if (this->labelDevice->text() == "Device: ")
        RundownWidgetHelper::setStyleSheetIfChanged(this->labelDevice, "color: firebrick;");
    else
        RundownWidgetHelper::setStyleSheetIfChanged(this->labelDevice, "");
}

void RundownMovieWidget::clearDelayedCommands()
{
    this->itemScheduler.cancel();
    this->autoLoopController.stop();

    this->paused = false;
    this->loaded = false;
    this->playing = false;
}

void RundownMovieWidget::setUsed(bool used)
{
    if (used)
    {
        if (this->frameItem->graphicsEffect() == NULL || this->labelThumbnail->graphicsEffect() == NULL || this->widgetOscTime->graphicsEffect() == NULL)
        {
            QGraphicsOpacityEffect* frameItemEffect = new QGraphicsOpacityEffect(this);
            frameItemEffect->setOpacity(0.25);

            QGraphicsOpacityEffect* labelThumbnailEffect = new QGraphicsOpacityEffect(this);
            labelThumbnailEffect->setOpacity(0.25);

            QGraphicsOpacityEffect* widgetOscTimeEffect = new QGraphicsOpacityEffect(this);
            widgetOscTimeEffect->setOpacity(0.25);

            this->frameItem->setGraphicsEffect(frameItemEffect);
            this->labelThumbnail->setGraphicsEffect(labelThumbnailEffect);
            this->widgetOscTime->setGraphicsEffect(widgetOscTimeEffect);
        }
    }
    else
    {
        this->frameItem->setGraphicsEffect(NULL);
        this->labelThumbnail->setGraphicsEffect(NULL);
        this->widgetOscTime->setGraphicsEffect(NULL);
    }
}

bool RundownMovieWidget::executeCommand(Playout::PlayoutType type)
{
    if (this->command.getDisabled()) return true;
    if (type == Playout::PlayoutType::Stop)
    {
        // Manual stop cancels the auto-loop countdown; a duration-scheduled stop
        // (ItemScheduler -> executeStop) must not, so the loop can re-fire.
        this->autoLoopController.stop();
        executeStop();
    }
    else if ((type == Playout::PlayoutType::Play && !this->command.getTriggerOnNext()) || type == Playout::PlayoutType::Update)
    {
        if (this->command.getDelay() < 0)
            return true;

        if (this->command.getAutoPlay())
        {
            executePlay();
        }
        else
        {
            if (!this->model.getDeviceName().isEmpty()) // The user need to select a device.
            {
                const QStringList& channelFormats = DatabaseManager::getInstance().getDeviceByName(this->model.getDeviceName()).getChannelFormats().split(",");
                if (this->command.getChannel() > channelFormats.count())
                    return true;

                this->itemScheduler.schedulePlayAndStop(
                    this->command.getDelay(),
                    this->command.getDuration(),
                    this->delayType,
                    DatabaseManager::getInstance().getFormat(channelFormats[this->command.getChannel() - 1]).getFramesPerSecond().toDouble());
            }
        }
    }
    else if (type == Playout::PlayoutType::PlayNow)
        executePlay();
    else if (type == Playout::PlayoutType::PauseResume)
        executePause();
    else if (type == Playout::PlayoutType::Load)
        executeLoad();
    else if (type == Playout::PlayoutType::Next)
    {
        if (this->command.getAutoPlay())
            executeNext();
        else if (this->command.getTriggerOnNext())
            executePlay();
    }
    else if (type == Playout::PlayoutType::Clear)
        executeClearVideolayer();
    else if (type == Playout::PlayoutType::ClearVideoLayer)
        executeClearVideolayer();
    else if (type == Playout::PlayoutType::ClearChannel)
        executeClearChannel();
    else if (type == Playout::PlayoutType::Preview)
        executeLoadPreview();

    if (this->active)
    {
        this->animation->setChannel(this->command.getChannel());
        this->animation->start(1);
    }

    return true;
}

void RundownMovieWidget::executeStop()
{
    this->itemScheduler.cancel();

    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        device->stop(this->command.getChannel(), this->command.getVideolayer());
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
            deviceShadow->stop(this->command.getChannel(), this->command.getVideolayer());
    }

    this->paused = false;
    this->loaded = false;
    this->playing = false;
    this->sendAutoPlay= false;
    this->fireAtEndOfClip = false;

    this->widgetOscTime->setPaused(this->paused);
    QTimer::singleShot(500, this, [this]() {
        this->widgetOscTime->reset();
        double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
        QString readable = RundownWidgetHelper::formatSeconds(secs);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
    });

    this->hasSentAutoPlay = false;
}

void RundownMovieWidget::executePlay()
{
    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        LayerTake take(*device, this->command.getChannel(), this->command.getVideolayer());
        // Apply embedded transforms atomically before content plays.
        if (this->command.getTransform().hasAnyTransform())
        {
            this->command.getTransform().applyDeferred(device.data(),
                this->command.getChannel(), this->command.getVideolayer());
            this->command.getTransform().commit(device.data(), this->command.getChannel());
        }
        else
        {
            this->command.getTransform().applyEntranceStart(device.data(),
                this->command.getChannel(), this->command.getVideolayer());
        }

        if (this->loaded)
        {
            device->play(this->command.getChannel(), this->command.getVideolayer());
        }
        else
        {
            if (this->command.getAutoPlay())
            {
                device->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                  this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                  this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                  this->command.getLoop(), true);
            }
            else
            {
                device->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                  this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                  this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                  this->command.getLoop(), this->command.getAutoPlay());
            }
        }

        // Entrance animation (after content is on-air).
        if (this->command.getTransform().entrance.has_value())
            this->command.getTransform().applyEntrance(device.data(),
                this->command.getChannel(), this->command.getVideolayer());
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice>  deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
        {
            LayerTake take(*deviceShadow, this->command.getChannel(), this->command.getVideolayer());
            // Apply embedded transforms atomically before content plays.
            if (this->command.getTransform().hasAnyTransform())
            {
                this->command.getTransform().applyDeferred(deviceShadow.data(),
                    this->command.getChannel(), this->command.getVideolayer());
                this->command.getTransform().commit(deviceShadow.data(), this->command.getChannel());
            }
            else
            {
                this->command.getTransform().applyEntranceStart(deviceShadow.data(),
                    this->command.getChannel(), this->command.getVideolayer());
            }

            if (this->loaded)
            {
                deviceShadow->play(this->command.getChannel(), this->command.getVideolayer());
            }
            else
            {
                if (this->command.getAutoPlay())
                {
                    deviceShadow->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                            this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                            this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                            this->command.getLoop(), true);
                }
                else
                {
                    deviceShadow->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                            this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                            this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                            this->command.getLoop(), this->command.getAutoPlay());
                }
            }

            // Entrance animation (after content is on-air).
            if (this->command.getTransform().entrance.has_value())
                this->command.getTransform().applyEntrance(deviceShadow.data(),
                    this->command.getChannel(), this->command.getVideolayer());
        }
    }

    if (this->markUsedItems)
        setUsed(true);

    this->paused = false;
    this->loaded = false;
    this->playing = true;
    this->hasSentAutoPlay = false;
    this->fireAtEndOfClip = false;

    if (this->command.getAutoPlay())
        this->sendAutoPlay= true;

    if (this->command.getAutoLoop())
    {
        this->autoLoopController.setContext(this->command.getChannel(), this->command.getVideolayer(),
                                            this->model.getLabel(), "MOVIE");
        this->autoLoopController.setDelaySeconds(this->command.getAutoLoopDelay());
        this->autoLoopController.restartCountdown();
    }
}

void RundownMovieWidget::executePause()
{
    if (!this->playing)
        return;

    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        if (this->paused)
            device->resume(this->command.getChannel(), this->command.getVideolayer());
        else
            device->pause(this->command.getChannel(), this->command.getVideolayer());
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
        {
            if (this->paused)
                deviceShadow->resume(this->command.getChannel(), this->command.getVideolayer());
            else
                deviceShadow->pause(this->command.getChannel(), this->command.getVideolayer());
        }
    }

    this->paused = !this->paused;

    this->widgetOscTime->setPaused(this->paused);
}

void RundownMovieWidget::executeLoad()
{
    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        device->loadMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                          this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                          this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                          this->command.getLoop(), this->command.getFreezeOnLoad(), false);
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice>  deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
        {
            deviceShadow->loadMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                    this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                    this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                    this->command.getLoop(), this->command.getFreezeOnLoad(), false);
        }
    }

    this->loaded = true;
    this->paused = false;
    this->playing = false;
    this->sendAutoPlay= false;
}

void RundownMovieWidget::executeLoadPreview()
{
    const QSharedPointer<DeviceModel> deviceModel = DeviceManager::getInstance().getDeviceModelByName(this->model.getDeviceName());
    if (deviceModel != NULL && deviceModel->getPreviewChannel() > 0)
    {
        const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
        if (device != NULL && device->isConnected())
        {
            device->playMovie(deviceModel->getPreviewChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                              this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                              this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                              this->command.getLoop(), false);
        }
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        if (model.getPreviewChannel() > 0)
        {
            const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
            if (deviceShadow != NULL && deviceShadow->isConnected())
            {
                deviceShadow->playMovie(model.getPreviewChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                        this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                        this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                        this->command.getLoop(), false);
            }
        }
    }
}

void RundownMovieWidget::executeNext()
{
    if (this->command.getAutoPlay())
    {
        const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
        if (device != NULL && device->isConnected())
        {
            LayerTake take(*device, this->command.getChannel(), this->command.getVideolayer());
            if (this->command.getTransform().hasAnyTransform())
            {
                this->command.getTransform().applyDeferred(device.data(),
                    this->command.getChannel(), this->command.getVideolayer());
                this->command.getTransform().commit(device.data(), this->command.getChannel());
            }
            else
            {
                this->command.getTransform().applyEntranceStart(device.data(),
                    this->command.getChannel(), this->command.getVideolayer());
            }

            device->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                              this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                              this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                              this->command.getLoop(), false);

            if (this->command.getTransform().entrance.has_value())
                this->command.getTransform().applyEntrance(device.data(),
                    this->command.getChannel(), this->command.getVideolayer());
        }

        foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
        {
            if (model.getShadow() == "No")
                continue;

            const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
            if (deviceShadow != NULL && deviceShadow->isConnected())
            {
                LayerTake take(*deviceShadow, this->command.getChannel(), this->command.getVideolayer());
                if (this->command.getTransform().hasAnyTransform())
                {
                    this->command.getTransform().applyDeferred(deviceShadow.data(),
                        this->command.getChannel(), this->command.getVideolayer());
                    this->command.getTransform().commit(deviceShadow.data(), this->command.getChannel());
                }
                else
                {
                    this->command.getTransform().applyEntranceStart(deviceShadow.data(),
                        this->command.getChannel(), this->command.getVideolayer());
                }

                deviceShadow->playMovie(this->command.getChannel(), this->command.getVideolayer(), this->command.getVideoName(),
                                        this->command.getTransition(), this->command.getTransitionDuration(), this->command.getTween(),
                                        this->command.getDirection(), this->command.getSeek(), this->command.getLength(),
                                        this->command.getLoop(), false);

                if (this->command.getTransform().entrance.has_value())
                    this->command.getTransform().applyEntrance(deviceShadow.data(),
                        this->command.getChannel(), this->command.getVideolayer());
            }
        }

        this->paused = false;
        this->loaded = false;
        this->playing = true;
        this->hasSentAutoPlay = false;
        this->fireAtEndOfClip = false;

        if (this->command.getAutoPlay())
            this->sendAutoPlay= true;
    }
}

void RundownMovieWidget::requestEndOfClipAutoPlay()
{
    this->fireAtEndOfClip = true;
}

void RundownMovieWidget::executeClearVideolayer()
{
    this->itemScheduler.cancel();
    this->autoLoopController.stop();

    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        device->clearVideolayer(this->command.getChannel(), this->command.getVideolayer());
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
            deviceShadow->clearVideolayer(this->command.getChannel(), this->command.getVideolayer());
    }

    this->paused = false;
    this->loaded = false;
    this->playing = false;
    this->sendAutoPlay= false;

    this->widgetOscTime->setPaused(this->paused);
    QTimer::singleShot(500, this, [this]() {
        this->widgetOscTime->reset();
        double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
        QString readable = RundownWidgetHelper::formatSeconds(secs);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
    });

    this->hasSentAutoPlay = false;
}

void RundownMovieWidget::executeClearChannel()
{
    this->itemScheduler.cancel();
    this->autoLoopController.stop();

    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device != NULL && device->isConnected())
    {
        device->clearChannel(this->command.getChannel());
        device->clearMixerChannel(this->command.getChannel());
    }

    foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
    {
        if (model.getShadow() == "No")
            continue;

        const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
        if (deviceShadow != NULL && deviceShadow->isConnected())
        {
            deviceShadow->clearChannel(this->command.getChannel());
            deviceShadow->clearMixerChannel(this->command.getChannel());
        }
    }

    this->paused = false;
    this->loaded = false;
    this->playing = false;
    this->sendAutoPlay= false;

    this->widgetOscTime->setPaused(this->paused);
    QTimer::singleShot(500, this, [this]() {
        this->widgetOscTime->reset();
        double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
        QString readable = RundownWidgetHelper::formatSeconds(secs);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
    });

    this->hasSentAutoPlay = false;
}

void RundownMovieWidget::checkGpiConnection()
{
    this->labelGpiConnected->setVisible(this->command.getAllowGpi());

    if (GpiManager::getInstance().getGpiDevice()->isConnected())
        this->labelGpiConnected->setPixmap(RundownWidgetHelper::gpiConnectedPixmap());
    else
        this->labelGpiConnected->setPixmap(RundownWidgetHelper::gpiDisconnectedPixmap());
}

void RundownMovieWidget::checkDeviceConnection()
{
    const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
    if (device == NULL)
        this->labelDisconnected->setVisible(true);
    else
    {
        this->widgetOscTime->reset();
        double secs = RundownWidgetHelper::timecodeToSeconds(this->model.getTimecode());
        QString readable = RundownWidgetHelper::formatSeconds(secs);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));
        this->labelDisconnected->setVisible(!device->isConnected());
    }
}

void RundownMovieWidget::queueOscSubscriptions()
{
    if (this->oscRebuildQueued)
        return;

    this->oscRebuildQueued = true;
    QTimer::singleShot(0, this, [this]() {
        this->oscRebuildQueued = false;
        configureOscSubscriptions();
    });
}

void RundownMovieWidget::configureOscSubscriptions()
{
    if (DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName()) == NULL)
            return;

    delete this->timeSubscription;
    this->timeSubscription = nullptr;

    delete this->clipSubscription;
    this->clipSubscription = nullptr;

    delete this->fpsSubscription;
    this->fpsSubscription = nullptr;

    delete this->nameSubscription;
    this->nameSubscription = nullptr;

    delete this->pausedSubscription;
    this->pausedSubscription = nullptr;

    delete this->loopSubscription;
    this->loopSubscription = nullptr;

    QString timeFilter = Osc::VIDEOLAYER_TIME_FILTER;
    timeFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
              .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
              .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->timeSubscription = new OscSubscription(timeFilter, this);
    QObject::connect(this->timeSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(timeSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString clipFilter = Osc::VIDEOLAYER_CLIP_FILTER;
    clipFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
              .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
              .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->clipSubscription = new OscSubscription(clipFilter, this);
    QObject::connect(this->clipSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(clipSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString fpsFilter = Osc::VIDEOLAYER_FPS_FILTER;
    fpsFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
             .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
             .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->fpsSubscription = new OscSubscription(fpsFilter, this);
    QObject::connect(this->fpsSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(fpsSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString nameFilter = Osc::VIDEOLAYER_NAME_FILTER;
    nameFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
              .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
              .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->nameSubscription = new OscSubscription(nameFilter, this);
    QObject::connect(this->nameSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(nameSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString pausedFilter = Osc::VIDEOLAYER_PAUSED_FILTER;
    pausedFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
                .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
                .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->pausedSubscription = new OscSubscription(pausedFilter, this);
    QObject::connect(this->pausedSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(pausedSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString loopFilter = Osc::VIDEOLAYER_LOOP_FILTER;
    loopFilter.replace("#IPADDRESS#", QString("%1").arg(DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName())->resolveIpAddress()))
              .replace("#CHANNEL#", QString("%1").arg(this->command.getChannel()))
              .replace("#VIDEOLAYER#", QString("%1").arg(this->command.getVideolayer()));
    this->loopSubscription = new OscSubscription(loopFilter, this);
    QObject::connect(this->loopSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(loopSubscriptionReceived(const QString&, const QList<QVariant>&)));

    if (!this->command.getAllowRemoteTriggering())
        return;

    delete this->stopControlSubscription;
    this->stopControlSubscription = nullptr;

    delete this->playControlSubscription;
    this->playControlSubscription = nullptr;

    delete this->playNowControlSubscription;
    this->playNowControlSubscription = nullptr;

    delete this->loadControlSubscription;
    this->loadControlSubscription = nullptr;

    delete this->pauseControlSubscription;
    this->pauseControlSubscription = nullptr;

    delete this->nextControlSubscription;
    this->nextControlSubscription = nullptr;

    delete this->updateControlSubscription;
    this->updateControlSubscription = nullptr;

    delete this->previewControlSubscription;
    this->previewControlSubscription = nullptr;

    delete this->clearControlSubscription;
    this->clearControlSubscription = nullptr;

    delete this->clearVideolayerControlSubscription;
    this->clearVideolayerControlSubscription = nullptr;

    delete this->clearChannelControlSubscription;
    this->clearChannelControlSubscription = nullptr;

    QString stopControlFilter = Osc::ITEM_CONTROL_STOP_FILTER;
    stopControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->stopControlSubscription = new OscSubscription(stopControlFilter, this);
    QObject::connect(this->stopControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(stopControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString playControlFilter = Osc::ITEM_CONTROL_PLAY_FILTER;
    playControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->playControlSubscription = new OscSubscription(playControlFilter, this);
    QObject::connect(this->playControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(playControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString playNowControlFilter = Osc::ITEM_CONTROL_PLAYNOW_FILTER;
    playNowControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->playNowControlSubscription = new OscSubscription(playNowControlFilter, this);
    QObject::connect(this->playNowControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(playNowControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString loadControlFilter = Osc::ITEM_CONTROL_LOAD_FILTER;
    loadControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->loadControlSubscription = new OscSubscription(loadControlFilter, this);
    QObject::connect(this->loadControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(loadControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString pauseControlFilter = Osc::ITEM_CONTROL_PAUSE_FILTER;
    pauseControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->pauseControlSubscription = new OscSubscription(pauseControlFilter, this);
    QObject::connect(this->pauseControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(pauseControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString nextControlFilter = Osc::ITEM_CONTROL_NEXT_FILTER;
    nextControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->nextControlSubscription = new OscSubscription(nextControlFilter, this);
    QObject::connect(this->nextControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(nextControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString updateControlFilter = Osc::ITEM_CONTROL_UPDATE_FILTER;
    updateControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->updateControlSubscription = new OscSubscription(updateControlFilter, this);
    QObject::connect(this->updateControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(updateControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString previewControlFilter = Osc::ITEM_CONTROL_PREVIEW_FILTER;
    previewControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->previewControlSubscription = new OscSubscription(previewControlFilter, this);
    QObject::connect(this->previewControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(previewControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString clearControlFilter = Osc::ITEM_CONTROL_CLEAR_FILTER;
    clearControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->clearControlSubscription = new OscSubscription(clearControlFilter, this);
    QObject::connect(this->clearControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(clearControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString clearVideolayerControlFilter = Osc::ITEM_CONTROL_CLEARVIDEOLAYER_FILTER;
    clearVideolayerControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->clearVideolayerControlSubscription = new OscSubscription(clearVideolayerControlFilter, this);
    QObject::connect(this->clearVideolayerControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(clearVideolayerControlSubscriptionReceived(const QString&, const QList<QVariant>&)));

    QString clearChannelControlFilter = Osc::ITEM_CONTROL_CLEARCHANNEL_FILTER;
    clearChannelControlFilter.replace("#UID#", this->command.getRemoteTriggerId());
    this->clearChannelControlSubscription = new OscSubscription(clearChannelControlFilter, this);
    QObject::connect(this->clearChannelControlSubscription, SIGNAL(subscriptionReceived(const QString&, const QList<QVariant>&)),
                     this, SLOT(clearChannelControlSubscriptionReceived(const QString&, const QList<QVariant>&)));
}

void RundownMovieWidget::channelChanged(int channel)
{
    this->labelChannel->setText(QString("%1").arg(channel));
    RundownWidgetHelper::updateChannelBadge(this->labelColor, channel, this->command.getVideolayer());

    queueOscSubscriptions();
}

void RundownMovieWidget::videolayerChanged(int videolayer)
{
    this->labelVideolayer->setText(QString::fromUtf8("\xe2\xa7\x89 %1").arg(videolayer));
    RundownWidgetHelper::updateChannelBadge(this->labelColor, this->command.getBaseChannel(), videolayer);

    queueOscSubscriptions();
}

void RundownMovieWidget::delayChanged(int delay)
{
    this->labelDelay->setText(RundownWidgetHelper::formatDelay(delay, this->delayType, RundownWidgetHelper::getChannelFps(this->model.getDeviceName(), this->command.getChannel())));
}

void RundownMovieWidget::allowGpiChanged(bool allowGpi)
{
    Q_UNUSED(allowGpi);

    checkGpiConnection();
}

void RundownMovieWidget::loopChanged(bool loop)
{
    this->labelLoopOverlay->setVisible(loop);

    // If the video is currently playing, send the CALL command to update loop on-the-fly.
    // This allows graceful exit from loop when disabled during playback.
    if (this->playing)
    {
        const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
        if (device != NULL && device->isConnected())
            device->setLoop(this->command.getChannel(), this->command.getVideolayer(), loop);

        foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
        {
            if (model.getShadow() == "No")
                continue;

            const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
            if (deviceShadow != NULL && deviceShadow->isConnected())
                deviceShadow->setLoop(this->command.getChannel(), this->command.getVideolayer(), loop);
        }
    }
}

void RundownMovieWidget::gpiConnectionStateChanged(bool connected, GpiDevice* device)
{
    Q_UNUSED(connected);
    Q_UNUSED(device);

    checkGpiConnection();
}

void RundownMovieWidget::remoteTriggerIdChanged(const QString& remoteTriggerId)
{
    queueOscSubscriptions();

    if (remoteTriggerId.trimmed().isEmpty() || !this->command.getAllowRemoteTriggering())
        this->labelRemoteTriggerId->setText("");
    else
        this->labelRemoteTriggerId->setText(QString::fromUtf8("\xe2\x87\xa5 %1").arg(remoteTriggerId));
}

void RundownMovieWidget::deviceConnectionStateChanged(CasparDevice& device)
{
    Q_UNUSED(device);

    checkDeviceConnection();
}

void RundownMovieWidget::deviceAdded(CasparDevice& device)
{
    // Only this item's own server. Every row hears every server being added -
    // each one at startup, and again for each one a Settings change adds - and
    // used to re-check its connection (which also resets its time display) and
    // rebuild its OSC subscriptions for all of them. Compared by the device
    // object rather than by address, so two servers on one address are told
    // apart; and the address lookup this replaces could return null.
    if (DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName()).data() != &device)
        return;

    if (DeviceManager::getInstance().getDeviceModelByAddress(device.getAddress())->getName() == this->model.getDeviceName())
        QObject::connect(&device, SIGNAL(connectionStateChanged(CasparDevice&)), this, SLOT(deviceConnectionStateChanged(CasparDevice&)));

    checkDeviceConnection();
    queueOscSubscriptions();
}

void RundownMovieWidget::timeSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    this->fileModel.setTime(arguments.at(0).toDouble());
    this->fileModel.setTotalTime(arguments.at(1).toDouble());

    // A time that moved: not frozen, and looked at again three seconds on.
    const double time = arguments.at(0).toDouble();
    if (time != this->lastTime)
    {
        this->lastTime = time;
        this->lastTimeChange = QDateTime::currentMSecsSinceEpoch();
        if (this->frozen)
            setFrozen(false);
        this->frozenTimer.start(int(frozenAfterMs()));
    }

    updateOscWidget();
}

bool RundownMovieWidget::clipTime(double* elapsed, double* total, bool* paused)
{
    if (!this->playing || this->fileModel.getTotalTime() <= 0)
        return false;
    *elapsed = this->fileModel.getTime();
    *total = this->fileModel.getTotalTime();
    *paused = this->paused;
    return true;
}

void RundownMovieWidget::checkFrozen()
{
    const bool now = FrozenRules::isFrozen(QDateTime::currentMSecsSinceEpoch(), this->lastTimeChange, this->lastTime,
                                           this->fileModel.getTotalTime(), this->playing, this->paused, frozenAfterMs());
    if (now != this->frozen)
        setFrozen(now);

    // Looked at every second while frozen, so a stop or a pause clears it.
    if (this->frozen)
        this->frozenTimer.start(1000);
}

void RundownMovieWidget::setFrozen(bool on)
{
    this->frozen = on;

    if (on && this->frozenBadge == nullptr)
    {
        this->frozenBadge = new QLabel("FROZEN", this->frameItem);
        this->frozenBadge->setAlignment(Qt::AlignCenter);
        this->frozenBadge->setStyleSheet("background-color: rgb(220, 40, 40); color: white; font-weight: bold; "
                                         "font-size: 9px; border-radius: 3px; padding: 0px 4px;");
        this->frozenBadge->setToolTip("The server's time for this clip has not moved for three seconds while it plays.");
        this->frozenBadge->adjustSize();
        this->frozenBadge->move(RundownWidgetHelper::BADGE_WIDTH + 74, 18);
    }
    if (this->frozenBadge != nullptr)
    {
        this->frozenBadge->setVisible(on);
        if (on)
            this->frozenBadge->raise();
    }

    FrozenOutputs::getInstance().report(this, this->model.getDeviceName(), this->command.getChannel(), on);
    if (on)
        EventManager::getInstance().fireStatusbarEvent(StatusbarEvent(
            QString("FROZEN: %1 on %2 channel %3 has not moved for three seconds")
                .arg(this->model.getLabel().isEmpty() ? this->model.getName() : this->model.getLabel(), this->model.getDeviceName())
                .arg(this->command.getChannel()), 8000, true));
}

void RundownMovieWidget::clipSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    this->fileModel.setClip(arguments.at(0).toDouble());
    this->fileModel.setTotalClip(arguments.at(1).toDouble());

    updateOscWidget();
}

void RundownMovieWidget::fpsSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    this->fileModel.setFramesPerSecond(arguments.at(0).toDouble());

    updateOscWidget();
}

void RundownMovieWidget::nameSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    QString name = arguments.at(0).toString();

    int extIndex = name.lastIndexOf('.');
    if (extIndex != -1)
        name.remove(extIndex, name.length()); // Remove extension.

    if (this->model.getName().toLower() != name.toLower())
        return; // Wrong file.

    this->fileModel.setName(arguments.at(0).toString());

    updateOscWidget();
}

void RundownMovieWidget::updateOscWidget()
{
    if (this->fileModel.getTime() > 0 && this->fileModel.getTotalTime() > 0 &&
        !this->fileModel.getName().isEmpty() && this->fileModel.getFramesPerSecond() > 0)
    {
        // file/clip is [in point, length played], file/time counts from the start of
        // the file (measured on 2.5, build 321): the countdown runs to in + length.
        const ClipWindow::Window window = ClipWindow::from(this->fileModel.getTime(), this->fileModel.getTotalTime(),
                                                           this->fileModel.getClip(), this->fileModel.getTotalClip());

        this->widgetOscTime->setFramesPerSecond(this->fileModel.getFramesPerSecond());
        this->widgetOscTime->setInOutTime(window.in, window.out);
        this->widgetOscTime->setProgress(this->fileModel.getTime());

        if (this->reverseOscTime)
            this->widgetOscTime->setTime(window.remaining);
        else
            this->widgetOscTime->setTime(window.elapsed);

        // Update duration label with the length that plays
        QString readable = RundownWidgetHelper::formatSeconds(window.length);
        this->labelDuration->setText(readable.isEmpty() ? QString::fromUtf8("\xe2\x8f\xb1 -") : QString::fromUtf8("\xe2\x8f\xb1 %1").arg(readable));

        // The item waiting behind this clip is taken as it ends.
        if (this->playing && this->fileModel.getTotalClip() > 0)
        {
            const QSharedPointer<CasparDevice> device = DeviceManager::getInstance().getDeviceByName(this->model.getDeviceName());
            if (device != NULL)
                device->clipRemaining(this->command.getChannel(), this->command.getVideolayer(), window.remaining, this->command.getLoop());

            foreach (const DeviceModel& model, DeviceManager::getInstance().getDeviceModels())
            {
                if (model.getShadow() == "No")
                    continue;

                const QSharedPointer<CasparDevice> deviceShadow = DeviceManager::getInstance().getDeviceByName(model.getName());
                if (deviceShadow != NULL)
                    deviceShadow->clipRemaining(this->command.getChannel(), this->command.getVideolayer(), window.remaining, this->command.getLoop());
            }
        }

        bool earlyEventFired = false;
        if (this->sendAutoPlay && !this->hasSentAutoPlay)
        {
            EventManager::getInstance().fireAutoPlayRundownItemEvent(AutoPlayRundownItemEvent(this));

            this->sendAutoPlay = false;
            this->hasSentAutoPlay = true;
            earlyEventFired = true;
        }

        // Fire end-of-clip event when requested (for video->still transitions).
        // This fires near the end of the clip so the next still plays at the right time.
        // Guard 1: Don't fire in the same call as the early event - the handler may have
        //          just set fireAtEndOfClip=true, and clip data may be stale.
        // Guard 2: Require at least 1 second of playtime to avoid false triggers from
        //          stale/transient OSC data during producer initialization.
        if (this->fireAtEndOfClip && !earlyEventFired &&
            this->fileModel.getTotalClip() > 0 && this->fileModel.getTime() > 1.0)
        {
            double remaining = window.remaining;
            double frameTime = 1.0 / this->fileModel.getFramesPerSecond();
            if (remaining <= frameTime * 2) // Within 2 frames of the end
            {
                EventManager::getInstance().fireAutoPlayRundownItemEvent(AutoPlayRundownItemEvent(this));
                this->fireAtEndOfClip = false;
            }
        }

        this->playing = true;

        // Fire playback progress event for the Now Playing panel
        EventManager::getInstance().firePlaybackProgressEvent(
            PlaybackProgressEvent(
                this->command.getChannel(),
                this->command.getVideolayer(),
                this->model.getLabel().isEmpty() ? this->model.getName() : this->model.getLabel(),
                "MOVIE",
                this->fileModel.getTime() - this->fileModel.getClip(),
                this->fileModel.getTotalTime(),
                this->fileModel.getClip(),
                this->fileModel.getTotalClip(),
                this->fileModel.getFramesPerSecond(),
                false, this->oscLoop));

        this->fileModel.setName("");
        this->fileModel.setTime(0);
        this->fileModel.setTotalTime(0);
        this->fileModel.setFramesPerSecond(0);
    }
}

void RundownMovieWidget::pausedSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    this->widgetOscTime->setPaused(arguments.at(0).toBool());
}

void RundownMovieWidget::loopSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    this->oscLoop = arguments.at(0).toBool();
    this->widgetOscTime->setLoop(this->oscLoop);
}

void RundownMovieWidget::autoPlayChanged(bool autoPlay)
{
    this->labelAutoPlay->setVisible(autoPlay);
}

void RundownMovieWidget::autoLoopChanged(bool autoLoop)
{
    if (autoLoop)
    {
        this->autoLoopController.setContext(this->command.getChannel(), this->command.getVideolayer(),
                                            this->model.getLabel(), "MOVIE");
        this->autoLoopController.setDelaySeconds(this->command.getAutoLoopDelay());
        this->autoLoopController.restartCountdown();
    }
    else
    {
        this->autoLoopController.stop();
    }
}

void RundownMovieWidget::autoLoopDelayChanged(int delay)
{
    this->autoLoopController.setDelaySeconds(delay);
}

void RundownMovieWidget::stopControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Stop);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Stop);
    }
}

void RundownMovieWidget::playControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Play);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Play);
    }
}

void RundownMovieWidget::playNowControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::PlayNow);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::PlayNow);
    }
}

void RundownMovieWidget::loadControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Load);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Load);
    }
}

void RundownMovieWidget::pauseControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::PauseResume);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::PauseResume);
    }
}

void RundownMovieWidget::nextControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Next);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Next);
    }
}

void RundownMovieWidget::updateControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Update);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Update);
    }
}

void RundownMovieWidget::previewControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Preview);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Preview);
    }
}

void RundownMovieWidget::clearControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::Clear);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::Clear);
    }
}

void RundownMovieWidget::clearVideolayerControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::ClearVideoLayer);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::ClearVideoLayer);
    }
}

void RundownMovieWidget::clearChannelControlSubscriptionReceived(const QString& predicate, const QList<QVariant>& arguments)
{
    Q_UNUSED(predicate);

    if (this->command.getAllowRemoteTriggering() && arguments.count() > 0 && arguments[0].toInt() > 0)
    {
        this->command.clearChannelOverride();
        if (RundownWidgetHelper::isItemChannelLocked(this))
            return;
        executeCommand(Playout::PlayoutType::ClearChannel);
        RundownWidgetHelper::logPlayoutAction(this, Playout::PlayoutType::ClearChannel);
    }
}

void RundownMovieWidget::setRundownDisabled(bool disabled)
{
    RundownWidgetHelper::applyDisabledStyle(this, this->labelLabel, disabled);

    if (disabled)
        this->autoLoopController.stop();
}
