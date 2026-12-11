#pragma once

#include "../Shared.h"
#include "AbstractRundownWidget.h"
#include "ui_RundownMovieWidget.h"

#include "Global.h"

#include "CasparDevice.h"

#include "GpiDevice.h"

#include "OscSubscription.h"
#include "Animations/ActiveAnimation.h"
#include "Commands/AbstractCommand.h"
#include "Commands/AbstractPlayoutCommand.h"
#include "Commands/MovieCommand.h"
#include "Events/Inspector/ChannelChangedEvent.h"
#include "Events/Inspector/DeviceChangedEvent.h"
#include "Events/Inspector/LabelChangedEvent.h"
#include "Events/Inspector/TargetChangedEvent.h"
#include "Events/Inspector/VideolayerChangedEvent.h"
#include "Models/LibraryModel.h"
#include "Models/OscFileModel.h"
#include "Utils/ItemScheduler.h"
#include "Utils/AutoLoopController.h"

#include <QtCore/QString>

#include <QtCore/QTimer>
#include <QtWidgets/QLabel>
#include <QtWidgets/QWidget>

class WIDGETS_EXPORT RundownMovieWidget : public QWidget, Ui::RundownMovieWidget, public AbstractRundownWidget, public AbstractPlayoutCommand
{
    Q_OBJECT

    public:
        explicit RundownMovieWidget(const LibraryModel& model, QWidget* parent = 0, const QString& color = Color::DEFAULT_TRANSPARENT_COLOR,
                                    bool active = false, bool loaded = false, bool paused = false, bool playing = false,
                                    bool inGroup = false, bool compactView = false);

        virtual AbstractRundownWidget* clone();

        virtual bool isGroup() const;
        virtual bool isInGroup() const;
        virtual bool executeCommand(Playout::PlayoutType type);

        virtual AbstractCommand* getCommand();
        virtual LibraryModel* getLibraryModel();

        virtual QString getColor() const;

        virtual void setExpanded(bool /* expanded */) {}
        virtual void setActive(bool active);
        virtual void setInGroup(bool inGroup);
        virtual void setColor(const QString& color);
        virtual void readProperties(boost::property_tree::wptree& pt);
        virtual void writeProperties(QXmlStreamWriter& writer);
        virtual void setCompactView(bool compactView);
        virtual void clearDelayedCommands();
        virtual void setUsed(bool used);
        virtual void setSelected(bool selected);
        virtual void setRundownDisabled(bool disabled);

        void requestEndOfClipAutoPlay();

        bool clipTime(double* elapsed, double* total, bool* paused) override;

    private:
        bool active = false;
        bool loaded = false;
        bool paused = false;
        bool playing = false;
        bool inGroup = false;
        bool compactView = false;
        QString color;
        LibraryModel model;
        MovieCommand command;
        ActiveAnimation* animation = nullptr;
        bool reverseOscTime = false;
        bool sendAutoPlay = false;
        bool hasSentAutoPlay = false;
        QString delayType;
        bool markUsedItems = false;
        bool useFreezeOnLoad = false;
        bool oscLoop = false;
        bool selected = false;
        bool fireAtEndOfClip = false;

        OscFileModel fileModel;

        // Frozen output (build 302, Common/FrozenRules.h): the server's time for
        // this clip stopped while it plays. Armed by time updates only, so a row
        // that hears no OSC costs nothing and never flags.
        QTimer frozenTimer;
        qint64 lastTimeChange = 0;
        double lastTime = -1;
        double lastTotal = 0; // the last total time reported, for checkFrozen (known issue 72)
        bool frozen = false;
        bool cleared = false; // taken off air by a Clear Output, until played again
        QLabel* frozenBadge = nullptr;
        void checkFrozen();
        void setFrozen(bool on);
        OscSubscription* timeSubscription = nullptr;
        OscSubscription* clipSubscription = nullptr;
        OscSubscription* fpsSubscription = nullptr;
        OscSubscription* nameSubscription = nullptr;
        OscSubscription* pausedSubscription = nullptr;
        OscSubscription* loopSubscription = nullptr;

        OscSubscription* stopControlSubscription = nullptr;
        OscSubscription* playControlSubscription = nullptr;
        OscSubscription* playNowControlSubscription = nullptr;
        OscSubscription* loadControlSubscription = nullptr;
        OscSubscription* pauseControlSubscription = nullptr;
        OscSubscription* nextControlSubscription = nullptr;
        OscSubscription* updateControlSubscription = nullptr;
        OscSubscription* previewControlSubscription = nullptr;
        OscSubscription* clearControlSubscription = nullptr;
        OscSubscription* clearVideolayerControlSubscription = nullptr;
        OscSubscription* clearChannelControlSubscription = nullptr;

        ItemScheduler itemScheduler;
        AutoLoopController autoLoopController;

        void updateOscWidget();
        void setThumbnail();
        void checkEmptyDevice();
        void checkGpiConnection();
        void checkDeviceConnection();
        void configureOscSubscriptions();
        // Every property read while a row loads - channel, layer, trigger id - asked
        // for a rebuild of its OSC subscriptions, about 70 us each: four per row. The
        // requests are gathered and the rebuild runs once, on the next event loop turn,
        // with the row's final settings. OSC is only delivered from the event loop, so
        // nothing can arrive in between.
        bool oscRebuildQueued = false;
        void queueOscSubscriptions();
        void setTimecode(const QString& timecode);

        Q_SLOT void channelChanged(int);
        Q_SLOT void executeClearVideolayer();
        Q_SLOT void executeClearChannel();
        Q_SLOT void executeLoad();
        Q_SLOT void executePlay();
        Q_SLOT void executePause();
        Q_SLOT void executeStop();
        Q_SLOT void executeNext();
        Q_SLOT void executeLoadPreview();
        Q_SLOT void videolayerChanged(int);
        Q_SLOT void delayChanged(int);
        Q_SLOT void allowGpiChanged(bool);
        Q_SLOT void loopChanged(bool);
        Q_SLOT void gpiConnectionStateChanged(bool, GpiDevice*);
        Q_SLOT void remoteTriggerIdChanged(const QString&);
        Q_SLOT void deviceConnectionStateChanged(CasparDevice&);
        Q_SLOT void deviceAdded(CasparDevice&);
        Q_SLOT void timeSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void clipSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void fpsSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void nameSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void pausedSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void loopSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void autoPlayChanged(bool);
        Q_SLOT void autoLoopChanged(bool);
        Q_SLOT void autoLoopDelayChanged(int);
        Q_SLOT void stopControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void playControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void playNowControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void loadControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void pauseControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void nextControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void updateControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void previewControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void clearControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void clearVideolayerControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void clearChannelControlSubscriptionReceived(const QString&, const QList<QVariant>&);
        Q_SLOT void videolayerChanged(const VideolayerChangedEvent&);
        Q_SLOT void channelChanged(const ChannelChangedEvent&);
        Q_SLOT void labelChanged(const LabelChangedEvent&);
        Q_SLOT void targetChanged(const TargetChangedEvent&);
        Q_SLOT void deviceChanged(const DeviceChangedEvent&);
};
