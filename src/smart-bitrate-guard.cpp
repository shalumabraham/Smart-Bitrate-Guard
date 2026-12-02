#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>

#include <QMainWindow>
#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QSpinBox>
#include <QProgressBar>
#include <QFrame>
#include <QTimer>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QByteArray>
#include <algorithm>
#include <cmath>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("smart-bitrate-guard", "en-US")
OBS_MODULE_AUTHOR("Shalu Mathew Abraham")


#ifdef _WIN32
static double measureUploadWindows(const QByteArray& payload) {
    HINTERNET hSession = WinHttpOpen(L"SmartBitrateGuard/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return -1.0;
    HINTERNET hConnect = WinHttpConnect(hSession, L"speed.cloudflare.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return -1.0; }
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", L"/__up", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return -1.0; }
    DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    auto t0 = std::chrono::steady_clock::now();
    BOOL ok = WinHttpSendRequest(hRequest, L"Content-Type: application/octet-stream\r\n", -1L, (LPVOID)payload.constData(), (DWORD)payload.size(), (DWORD)payload.size(), 0);
    if (ok) ok = WinHttpReceiveResponse(hRequest, NULL);
    auto t1 = std::chrono::steady_clock::now();
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    if (!ok) return -1.0;
    double sec = std::chrono::duration<double>(t1 - t0).count();
    if (sec <= 0.001) sec = 0.001;
    return (payload.size() * 8.0) / (sec * 1000000.0);
}
#endif

class SmartBitrateGuardWidget : public QWidget {
    QLabel* statusBadge_ = nullptr;
    QLabel* alertBanner_ = nullptr;
    QLabel* speedLabel_ = nullptr;
    QLabel* ytBitrateLabel_ = nullptr;
    QLabel* fbBitrateLabel_ = nullptr;
    QSpinBox* ytMaxSpin_ = nullptr;
    QSpinBox* fbMaxSpin_ = nullptr;
    QCheckBox* autoAdjustCb_ = nullptr;
    QCheckBox* dualStreamCb_ = nullptr;
    QCheckBox* autoStartStopCb_ = nullptr;
    QPushButton* smartStartBtn_ = nullptr;
    QPushButton* stopGuardBtn_ = nullptr;
    QProgressBar* healthBar_ = nullptr;

    QNetworkAccessManager* netManager_ = nullptr;
    QTimer* monitorTimer_ = nullptr;
    bool isTesting_ = false;
    bool isGuarding_ = false;
    bool pendingStartAfterTest_ = false;

    int currentYtKbps_ = 6000;
    int currentFbKbps_ = 4000;
    double measuredUploadMbps_ = 0.0;
    uint64_t lastTotalFrames_ = 0;
    uint64_t lastDroppedFrames_ = 0;

public:
    explicit SmartBitrateGuardWidget(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setWindowTitle("Smart Bitrate Guard");
        setObjectName("smart-bitrate-guard-dock");

        netManager_ = new QNetworkAccessManager(this);
        monitorTimer_ = new QTimer(this);
        monitorTimer_->setInterval(4000);
        connect(monitorTimer_, &QTimer::timeout, this, &SmartBitrateGuardWidget::OnMonitorTick);

        setStyleSheet(
            "QWidget#smart-bitrate-guard-dock { background-color: #111827; color: #f3f4f6; }"
            "QFrame#card { background-color: #1f2937; border: 1px solid #374151; border-radius: 8px; }"
            "QLabel { color: #e5e7eb; background: transparent; }"
            "QSpinBox { background-color: #111827; color: #38bdf8; border: 1px solid #374151; border-radius: 5px; padding: 3px 6px; font-weight: bold; }"
            "QCheckBox { color: #d1d5db; font-size: 12px; font-weight: 600; }"
            "QPushButton#btn-smart-start { background-color: #10b981; color: #ffffff; border: none; border-radius: 6px; padding: 9px; font-weight: 800; font-size: 13px; }"
            "QPushButton#btn-smart-start:hover { background-color: #059669; }"
            "QPushButton#btn-smart-start:disabled { background-color: #374151; color: #9ca3af; }"
            "QPushButton#btn-stop { background-color: #ef4444; color: #ffffff; border: none; border-radius: 6px; padding: 9px; font-weight: 800; font-size: 12px; }"
            "QPushButton#btn-stop:hover { background-color: #dc2626; }"
            "QPushButton#btn-stop:disabled { background-color: #374151; color: #9ca3af; }"
            "QProgressBar { background-color: #111827; border: 1px solid #374151; border-radius: 5px; text-align: center; color: #ffffff; font-weight: bold; height: 16px; }"
            "QProgressBar::chunk { background-color: #10b981; border-radius: 4px; }"
        );

        auto mainLayout = new QVBoxLayout(this);
        mainLayout->setContentsMargins(10, 10, 10, 10);
        mainLayout->setSpacing(8);

        // Header Banner
        auto header = new QFrame(this);
        header->setObjectName("card");
        auto hLayout = new QHBoxLayout(header);
        hLayout->setContentsMargins(10, 7, 10, 7);
        auto titleLbl = new QLabel(u8"🛡️ SMART BITRATE GUARD", header);
        titleLbl->setStyleSheet("color: #38bdf8; font-weight: 800; font-size: 13px;");
        statusBadge_ = new QLabel(u8"READY", header);
        statusBadge_->setStyleSheet("background-color: #0284c7; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
        hLayout->addWidget(titleLbl);
        hLayout->addStretch(1);
        hLayout->addWidget(statusBadge_);
        mainLayout->addWidget(header);

        // Red Alert Warning Banner (Hidden until internet drops)
        alertBanner_ = new QLabel(u8"🚨 CRITICAL WARNING: INTERNET CONNECTION LOST / 0 KBPS!", this);
        alertBanner_->setWordWrap(true);
        alertBanner_->setAlignment(Qt::AlignCenter);
        alertBanner_->setStyleSheet("background-color: #dc2626; color: #ffffff; font-weight: 900; font-size: 12px; padding: 8px; border-radius: 6px; border: 1px solid #fca5a5;");
        alertBanner_->setVisible(false);
        mainLayout->addWidget(alertBanner_);

        // Live Line Health Monitor Card
        auto monitorCard = new QFrame(this);
        monitorCard->setObjectName("card");
        auto mLayout = new QVBoxLayout(monitorCard);
        mLayout->setContentsMargins(10, 8, 10, 8);
        mLayout->setSpacing(6);

        speedLabel_ = new QLabel(u8"📊 Line Speed: Waiting for Smart Start...", monitorCard);
        speedLabel_->setStyleSheet("font-weight: bold; font-size: 12px; color: #a7f3d0;");
        mLayout->addWidget(speedLabel_);

        healthBar_ = new QProgressBar(monitorCard);
        healthBar_->setRange(0, 100);
        healthBar_->setValue(0);
        healthBar_->setFormat("Line Health: %p%");
        mLayout->addWidget(healthBar_);

        auto splitGrid = new QGridLayout();
        ytBitrateLabel_ = new QLabel(u8"▶ YouTube (OBS Main): -- kbps", monitorCard);
        ytBitrateLabel_->setStyleSheet("color: #f87171; font-weight: bold; font-size: 12px;");
        fbBitrateLabel_ = new QLabel(u8"📘 Facebook (Multi-RTMP): -- kbps", monitorCard);
        fbBitrateLabel_->setStyleSheet("color: #60a5fa; font-weight: bold; font-size: 12px;");
        splitGrid->addWidget(ytBitrateLabel_, 0, 0);
        splitGrid->addWidget(fbBitrateLabel_, 1, 0);
        mLayout->addLayout(splitGrid);
        mainLayout->addWidget(monitorCard);

        // Max Ceiling Settings Card
        auto cfgCard = new QFrame(this);
        cfgCard->setObjectName("card");
        auto cfgLayout = new QGridLayout(cfgCard);
        cfgLayout->setContentsMargins(10, 8, 10, 8);
        cfgLayout->setSpacing(6);

        cfgLayout->addWidget(new QLabel("YouTube Max Cap:", cfgCard), 0, 0);
        ytMaxSpin_ = new QSpinBox(cfgCard);
        ytMaxSpin_->setRange(1500, 25000);
        ytMaxSpin_->setSingleStep(500);
        ytMaxSpin_->setValue(13500);
        ytMaxSpin_->setSuffix(" kbps");
        cfgLayout->addWidget(ytMaxSpin_, 0, 1);

        cfgLayout->addWidget(new QLabel("Facebook Max Cap:", cfgCard), 1, 0);
        fbMaxSpin_ = new QSpinBox(cfgCard);
        fbMaxSpin_->setRange(1000, 15000);
        fbMaxSpin_->setSingleStep(500);
        fbMaxSpin_->setValue(8000);
        fbMaxSpin_->setSuffix(" kbps");
        cfgLayout->addWidget(fbMaxSpin_, 1, 1);

        dualStreamCb_ = new QCheckBox(u8"🔀 Multi-Stream Smart Split (YouTube + Facebook)", cfgCard);
        dualStreamCb_->setChecked(true);
        cfgLayout->addWidget(dualStreamCb_, 2, 0, 1, 2);

        autoAdjustCb_ = new QCheckBox(u8"📉📈 Real-Time Auto-Adjust During Live", cfgCard);
        autoAdjustCb_->setChecked(true);
        cfgLayout->addWidget(autoAdjustCb_, 3, 0, 1, 2);
        autoStartStopCb_ = new QCheckBox(u8"🎬 Auto Start/Stop OBS Live Stream", cfgCard);
        autoStartStopCb_->setChecked(false);
        cfgLayout->addWidget(autoStartStopCb_, 4, 0, 1, 2);
        mainLayout->addWidget(cfgCard);

        // Action Buttons
        auto btnRow = new QHBoxLayout();
        btnRow->setSpacing(6);
        smartStartBtn_ = new QPushButton(u8"⚡ SMART START", this);
        smartStartBtn_->setObjectName("btn-smart-start");
        stopGuardBtn_ = new QPushButton(u8"■ STOP", this);
        stopGuardBtn_->setObjectName("btn-stop");
        stopGuardBtn_->setEnabled(false);

        btnRow->addWidget(smartStartBtn_, 2);
        btnRow->addWidget(stopGuardBtn_, 1);
        mainLayout->addLayout(btnRow);

        connect(smartStartBtn_, &QPushButton::clicked, this, &SmartBitrateGuardWidget::OnSmartStartClicked);
        connect(stopGuardBtn_, &QPushButton::clicked, this, &SmartBitrateGuardWidget::OnStopClicked);

        mainLayout->addStretch(1);

        // Branding Footer
        auto footer = new QLabel(
            u8"<div align='center'><a href=\"https://www.instagram.com/shalumabraham/\" style=\"color:#9ca3af; text-decoration:none; font-weight:600; font-size:11px;\">✨ Developed by Shalu Mathew Abraham</a></div>",
            this
        );
        footer->setTextFormat(Qt::RichText);
        footer->setTextInteractionFlags(Qt::TextBrowserInteraction);
        footer->setOpenExternalLinks(true);
        mainLayout->addWidget(footer);
    }

    void OnSmartStartClicked()
    {
        if (isTesting_) return;
        alertBanner_->setVisible(false);
        statusBadge_->setText("TESTING LINE...");
        statusBadge_->setStyleSheet("background-color: #d97706; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
        speedLabel_->setText(u8"⏳ Checking upload line speed (3s)...");
        smartStartBtn_->setEnabled(false);
        pendingStartAfterTest_ = true;
        RunUploadSpeedCheck();
    }

    void OnStopClicked()
    {
        isGuarding_ = false;
        pendingStartAfterTest_ = false;
        isTesting_ = false;
        monitorTimer_->stop();
        if (autoStartStopCb_->isChecked() && obs_frontend_streaming_active()) {
            obs_frontend_streaming_stop();
        }
        smartStartBtn_->setEnabled(true);
        stopGuardBtn_->setEnabled(false);
        statusBadge_->setText("STOPPED");
        statusBadge_->setStyleSheet("background-color: #4b5563; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
    }

    void RunUploadSpeedCheck()
    {
        if (isTesting_) return;
        isTesting_ = true;

        // 1.5 MB payload upload test to Cloudflare speed endpoint for real-world upload measurement
        QByteArray payload(1500 * 1024, 'A');
        QNetworkRequest req(QUrl("https://speed.cloudflare.com/__up"));
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
        req.setTransferTimeout(3500);

        auto* timer = new QElapsedTimer();
        timer->start();

        #ifdef _WIN32
    QMetaObject::invokeMethod(this, [this, payload]() {
        double mbps = measureUploadWindows(payload);
        isTesting_ = false;
        if (mbps > 0.0) {
            measuredUploadMbps_ = mbps;
            AllocateSafeBitrates(measuredUploadMbps_);
            if (pendingStartAfterTest_) {
                pendingStartAfterTest_ = false;
                isGuarding_ = true;
                stopGuardBtn_->setEnabled(true);
                statusBadge_->setText("LIVE GUARDING");
                statusBadge_->setStyleSheet("background-color: #059669; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
                if (autoStartStopCb_->isChecked() && !obs_frontend_streaming_active()) {
                    obs_frontend_streaming_start();
                }
                monitorTimer_->start();
            }
        } else {
            measuredUploadMbps_ = 0.0;
            pendingStartAfterTest_ = false;
            smartStartBtn_->setEnabled(true);
            AllocateSafeBitrates(0.0);
        }
    }, Qt::QueuedConnection);
    return;
#endif
    QNetworkReply* reply = netManager_->post(req, payload);
        connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError>&){ reply->ignoreSslErrors(); });
        connect(reply, &QNetworkReply::finished, this, [this, reply, timer, payloadSize = payload.size()]() {
            isTesting_ = false;
            qint64 elapsedMs = timer->elapsed();
            delete timer;

            if (reply->error() != QNetworkReply::NoError || elapsedMs <= 0) {
                measuredUploadMbps_ = 0.0;
                ShowRedConnectionWarning();
                if (pendingStartAfterTest_) {
                    pendingStartAfterTest_ = false;
                    smartStartBtn_->setEnabled(true);
                }
                reply->deleteLater();
                return;
            }

            alertBanner_->setVisible(false);
            double seconds = elapsedMs / 1000.0;
            double bits = static_cast<double>(payloadSize) * 8.0;
            measuredUploadMbps_ = (bits / seconds) / 1000000.0;

            AllocateSafeBitrates(measuredUploadMbps_);

            if (pendingStartAfterTest_) {
                pendingStartAfterTest_ = false;
                isGuarding_ = true;
                stopGuardBtn_->setEnabled(true);
                statusBadge_->setText("LIVE GUARDING");
                statusBadge_->setStyleSheet("background-color: #059669; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
                if (autoStartStopCb_->isChecked() && !obs_frontend_streaming_active()) {
                    obs_frontend_streaming_start();
                }
                monitorTimer_->start();
            }

            reply->deleteLater();
        });
    }

    void AllocateSafeBitrates(double uploadMbps)
    {
        int totalSafeKbps = static_cast<int>(uploadMbps * 1000.0 * 0.85);
        int ytCap = ytMaxSpin_->value();
        int fbCap = fbMaxSpin_->value();
        int ytTarget = 6000;
        int fbTarget = 4000;

        if (totalSafeKbps > 200) {
            if (dualStreamCb_->isChecked()) {
                ytTarget = std::min(ytCap, static_cast<int>(totalSafeKbps * 0.65));
                fbTarget = std::min(fbCap, totalSafeKbps - ytTarget);
            } else {
                ytTarget = std::min(ytCap, totalSafeKbps);
                fbTarget = 0;
            }
        } else {
            ytTarget = std::min(ytCap, 1500);
            fbTarget = 0;
        }

        currentYtKbps_ = ytTarget;
        currentFbKbps_ = fbTarget;
        ApplyBitratesToOBSEncoders(currentYtKbps_, currentFbKbps_);


        speedLabel_->setText(QString(u8"📊 Upload Speed: %1 Mbps (Safe Budget: %2 kbps)")
            .arg(uploadMbps, 0, 'f', 2)
            .arg(totalSafeKbps));

        int healthPct = std::min(100, static_cast<int>((uploadMbps / 25.0) * 100.0));
        healthBar_->setValue(std::max(10, healthPct));
        ytBitrateLabel_->setText(QString(u8"▶ YouTube (OBS Main): %1 kbps").arg(currentYtKbps_));
        if (dualStreamCb_->isChecked()) {
            fbBitrateLabel_->setText(QString(u8"📘 Facebook (Multi-RTMP): %1 kbps").arg(currentFbKbps_));
        } else {
            fbBitrateLabel_->setText(u8"📘 Facebook (Multi-RTMP): Single Stream Mode");
        }
    }

    void ApplyBitratesToOBSEncoders(int ytKbps, int fbKbps)
    {
        // 1. Update OBS Main Streaming Encoder (YouTube)
        OBSOutputAutoRelease streamOut = obs_frontend_get_streaming_output();
        if (streamOut) {
            OBSEncoder mainVenc = obs_output_get_video_encoder(streamOut);
            if (mainVenc) {
                OBSDataAutoRelease settings = obs_encoder_get_settings(mainVenc);
                if (settings) {
                    obs_data_set_int(settings, "bitrate", ytKbps);
                    obs_encoder_update(mainVenc, settings);
                }
            }
        }

        // 2. Update any Multi-RTMP Custom Encoders (Facebook) if loaded in OBS
        if (fbKbps > 0) {
            obs_enum_encoders([](void* param, obs_encoder_t* enc) -> bool {
                int targetFb = *static_cast<int*>(param);
                const char* name = obs_encoder_get_name(enc);
                if (name && std::string(name).find("multi-rtmp-venc") != std::string::npos) {
                    OBSDataAutoRelease settings = obs_encoder_get_settings(enc);
                    if (settings) {
                        obs_data_set_int(settings, "bitrate", targetFb);
                        obs_encoder_update(enc, settings);
                    }
                }
                return true;
            }, &fbKbps);
        }
    }

    void ShowRedConnectionWarning()
    {
        alertBanner_->setVisible(true);
        statusBadge_->setText("OFFLINE / DROP");
        statusBadge_->setStyleSheet("background-color: #dc2626; color: #ffffff; font-weight: 800; font-size: 10px; padding: 3px 7px; border-radius: 4px;");
        speedLabel_->setText(u8"🚨 Upload Speed: 0.00 Mbps — Network Disconnected!");
        healthBar_->setValue(0);
    }

    void OnMonitorTick()
    {
        if (!isGuarding_) return;

        // Check dropped frames on active OBS stream output
        OBSOutputAutoRelease streamOut = obs_frontend_get_streaming_output();
        if (streamOut && obs_output_active(streamOut)) {
            uint64_t totalFrames = obs_output_get_total_frames(streamOut);
            uint64_t droppedFrames = obs_output_get_frames_dropped(streamOut);

            uint64_t deltaFrames = totalFrames - lastTotalFrames_;
            uint64_t deltaDropped = droppedFrames - lastDroppedFrames_;
            lastTotalFrames_ = totalFrames;
            lastDroppedFrames_ = droppedFrames;

            if (deltaFrames > 0 && deltaDropped > (deltaFrames / 10) && autoAdjustCb_->isChecked()) {
                // High frame drop detected (>10%) -> immediately step down bitrate by 25%
                currentYtKbps_ = std::max(800, static_cast<int>(currentYtKbps_ * 0.75));
                if (dualStreamCb_->isChecked())
                    currentFbKbps_ = std::max(500, static_cast<int>(currentFbKbps_ * 0.75));
                ApplyBitratesToOBSEncoders(currentYtKbps_, currentFbKbps_);
                ytBitrateLabel_->setText(QString(u8"▶ YouTube (OBS Main): %1 kbps (Step-Down)").arg(currentYtKbps_));
                if (dualStreamCb_->isChecked())
                    fbBitrateLabel_->setText(QString(u8"📘 Facebook (Multi-RTMP): %1 kbps (Step-Down)").arg(currentFbKbps_));
            }
        }

        // Re-measure live line bandwidth to step up back toward 13,500 / 8,000 kbps when speed recovers
        if (autoAdjustCb_->isChecked() && !isTesting_) {
            RunUploadSpeedCheck();
        }
    }
};

bool obs_module_load(void)
{
    auto mainwin = static_cast<QMainWindow*>(obs_frontend_get_main_window());
    if (!mainwin)
        return false;

    auto dock = new SmartBitrateGuardWidget(mainwin);
    if (!obs_frontend_add_dock_by_id("smart-bitrate-guard-dock", "Smart Bitrate Guard", dock)) {
        delete dock;
        return false;
    }

    blog(LOG_INFO, "[Smart Bitrate Guard] Loaded successfully - Developed by Shalu Mathew Abraham");
    return true;
}

const char* obs_module_description(void)
{
    return "Smart Bitrate Guard - Intelligent OBS Studio Bitrate Controller by Shalu Mathew Abraham";
}
