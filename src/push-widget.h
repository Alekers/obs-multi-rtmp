#include "pch.h"

class PushWidget : virtual public QWidget {
public:
    virtual ~PushWidget() {}
    virtual bool ShowEditDlg() = 0;
    virtual void StartStreaming() = 0;
    virtual void StopStreaming() = 0;
    virtual bool IsRunning() = 0;
    virtual bool IsBusy() = 0;
    virtual void OnOBSEvent(obs_frontend_event ev) = 0;
    virtual QAction* GetDeleteAction() = 0;
    // Change participation only while idle; never stop a live target from the menu.
    virtual bool GetEnabled() = 0;
    virtual void SetEnabled(bool enabled) = 0;
};

class MainOutputStatsWidget : virtual public QWidget {
public:
    virtual ~MainOutputStatsWidget() {}
    virtual void OnOBSEvent(obs_frontend_event ev) = 0;
};

PushWidget* createPushWidget(const std::string& targetId, QWidget* parent = 0);
MainOutputStatsWidget* createMainOutputStatsWidget(QWidget* parent = 0);
