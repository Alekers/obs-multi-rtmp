#include "pch.h"
#include "helpers.h"
#include "output-stats.h"
#include <cmath>
#include <regex>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include "push-widget.h"
#include "edit-widget.h"
#include "output-config.h"
#include "protocols.h"

#include "obs.hpp"

namespace
{
// The same dock is often a narrow floating window or a full-width tab.
// Keep the controls on the first line and move metrics below only if needed.
class OutputRowFlow final : public QObject
{
public:
    OutputRowFlow(QWidget* row, QGridLayout* layout, QLabel* title, QLabel* message,
                  QLabel* network, QWidget* action, QWidget* more = nullptr)
        : QObject(row), row_(row), layout_(layout), title_(title), message_(message),
          network_(network), action_(action), more_(more)
    {
        message_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        message_->setTextFormat(Qt::PlainText);
        network_->setTextFormat(Qt::PlainText);
        network_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        network_->hide();
        row_->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (obj == row_ && (e->type() == QEvent::Resize || e->type() == QEvent::LayoutRequest ||
                            e->type() == QEvent::Show || e->type() == QEvent::FontChange))
            Reflow();
        return false;
    }

private:
    void Reflow()
    {
        const int gap = layout_->horizontalSpacing();
        const int available = row_->width() - layout_->contentsMargins().left()
                            - layout_->contentsMargins().right() - 12 - gap;
        const int actions = action_->width() + gap + (more_ ? more_->width() + gap : 0);
        const int titleWidth = (std::max)(title_->minimumWidth(), title_->sizeHint().width());
        const int textWidth = message_->fontMetrics().horizontalAdvance(message_->text());
        const bool split = titleWidth + gap + textWidth + actions + 2 > available;
        if (split != split_) {
            split_ = split;
            layout_->removeWidget(message_);
            if (split)
                layout_->addWidget(message_, 1, 1, 1, more_ ? 4 : 3);
            else
                layout_->addWidget(message_, 0, 2);
            message_->setAlignment((split ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
        }

        // Wrap at a metric boundary, never between the label and its value.
        if (network_->isHidden())
            return;
        const auto sep = QStringLiteral(" · ");
        const auto full = QString(network_->text()).replace(QLatin1Char('\n'), sep);
        QString formatted;
        QString line;
        for (const auto& part : full.split(sep)) {
            const QString candidate = line.isEmpty() ? part : line + sep + part;
            if (!line.isEmpty() && network_->fontMetrics().horizontalAdvance(candidate) > available - 2) {
                formatted += line + QLatin1Char('\n');
                line = part;
            } else {
                line = candidate;
            }
        }
        formatted += line;
        if (formatted != network_->text())
            network_->setText(formatted);
    }

    QWidget* row_;
    QGridLayout* layout_;
    QLabel* title_;
    QLabel* message_;
    QLabel* network_;
    QWidget* action_;
    QWidget* more_;
    bool split_ = false;
};

QString FormatBitrate(double bps)
{
    static constexpr const char* units[] = {"bps", "Kbps", "Mbps", "Gbps", "Tbps"};
    size_t index = 0;
    while (bps >= 1000.0 && index + 1 < sizeof(units) / sizeof(*units)) {
        bps /= 1000.0;
        ++index;
    }
    return QStringLiteral("%1 %2").arg(bps, 0, 'f', index == 0 ? 0 : (bps < 10 ? 2 : 1))
        .arg(QString::fromLatin1(units[index]));
}

QString FormatLoss(double percent)
{
    if (percent > 0 && percent < 0.05)
        return QStringLiteral("<0.1");
    return QString::number(percent, 'f', 1);
}

QString FormatNetworkStats(const OutputStatsSnapshot& stats)
{
    QStringList parts;
    if (stats.dropped_frames == 0) {
        parts << QString::fromUtf8(obs_module_text("Stats.Network.NoLoss"));
    } else {
        parts << QString::fromUtf8(obs_module_text("Stats.Network.Recent")).arg(FormatLoss(stats.recent_loss_percent))
              << QString::fromUtf8(obs_module_text("Stats.Network.Total")).arg(FormatLoss(stats.total_loss_percent));
    }

    if (stats.congestion_percent >= 1.0) {
        parts << QString::fromUtf8(obs_module_text("Stats.Network.Congestion"))
                     .arg(QString::number(stats.congestion_percent, 'f', 0));
    }
    return parts.join(QStringLiteral(" · "));
}

QString FormatNetworkStatsTooltip(const OutputStatsSnapshot& stats)
{
    return QString::fromUtf8(obs_module_text("Stats.Network.Tooltip"))
        .arg(FormatLoss(stats.recent_loss_percent))
        .arg(QString::number(stats.dropped_frames))
        .arg(QString::number(stats.total_frames))
        .arg(FormatLoss(stats.total_loss_percent))
        .arg(QString::number(stats.congestion_percent, 'f', 0));
}

enum class StreamHealth
{
    Inactive,
    Healthy,
    Warning,
    Error,
};

void SetStatusDot(QLabel* label, StreamHealth health)
{
    label->setText(QString(QChar(0x25CF)));
    switch (health) {
    case StreamHealth::Healthy:
        label->setStyleSheet("color: #49c66a;");
        break;
    case StreamHealth::Warning:
        label->setStyleSheet("color: #ffb020;");
        break;
    case StreamHealth::Error:
        label->setStyleSheet("color: #ff4d4d;");
        break;
    default:
        label->setStyleSheet("color: #777777;");
        break;
    }
}

StreamHealth UpdateNetworkStatsLabel(QLabel* label, const OutputStatsSnapshot& stats)
{
    label->setTextFormat(Qt::PlainText);
    label->setText(FormatNetworkStats(stats));
    label->show();
    label->setToolTip(FormatNetworkStatsTooltip(stats));

    if (stats.recent_loss_percent > 5.0 || stats.congestion_percent >= 80.0) {
        label->setStyleSheet("color: #ff4d4d;");
        return StreamHealth::Error;
    } else if (stats.recent_loss_percent > 1.0 || stats.congestion_percent >= 50.0) {
        label->setStyleSheet("color: #ffb020;");
        return StreamHealth::Warning;
    } else {
        label->setStyleSheet("");
        return StreamHealth::Healthy;
    }
}

OutputStatsSnapshot ReadStats(OutputStatsTracker& tracker, obs_output_t* output, StatsClock::time_point now)
{
    return tracker.Update(now, obs_output_get_total_bytes(output),
        (std::max)(0, obs_output_get_total_frames(output)),
        (std::max)(0, obs_output_get_frames_dropped(output)), obs_output_get_congestion(output));
}

void ShowStats(QLabel* summary, QLabel* network, QLabel* dot, const OutputStatsSnapshot& stats,
               StatsClock::duration elapsed)
{
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
    const auto text = QStringLiteral("%1:%2:%3  %4  %5 FPS")
        .arg(static_cast<qlonglong>(seconds / 3600), 2, 10, QLatin1Char('0'))
        .arg(static_cast<int>(seconds / 60 % 60), 2, 10, QLatin1Char('0'))
        .arg(static_cast<int>(seconds % 60), 2, 10, QLatin1Char('0'))
        .arg(FormatBitrate(stats.bitrate_bps))
        .arg(static_cast<int>(std::round(stats.fps)));
    summary->setText(text);
    summary->setToolTip(text);
    SetStatusDot(dot, UpdateNetworkStatsLabel(network, stats));
}
}

class SharedSceneView final
{
    OBSEncoder encoder_;
    obs_view_t* view_ = nullptr;
    video_t* video_ = nullptr;
    std::mutex source_mutex_;

public:
    explicit SharedSceneView(obs_encoder_t* encoder)
        : encoder_(encoder)
    {
    }

    ~SharedSceneView()
    {
        if (!view_)
            return;

        obs_view_remove(view_);
        OBSSourceAutoRelease source = obs_view_get_source(view_, 0);
        if (source)
            obs_source_dec_active(source);
        obs_view_set_source(view_, 0, nullptr);
        obs_view_destroy(view_);
    }

    bool Initialize(obs_source_t* source)
    {
        if (!source)
            return false;

        view_ = obs_view_create();
        if (!view_)
            return false;

        obs_view_set_source(view_, 0, source);
        obs_source_inc_active(source);
        video_ = obs_view_add(view_);
        return video_ != nullptr;
    }

    bool SetSource(obs_source_t* source)
    {
        if (!view_ || !source)
            return false;

        std::lock_guard<std::mutex> lock(source_mutex_);
        OBSSourceAutoRelease current = obs_view_get_source(view_, 0);
        if (current == source)
            return true;

        obs_view_set_source(view_, 0, source);
        if (current)
            obs_source_dec_active(current);
        obs_source_inc_active(source);
        return true;
    }

    video_t* Video() const
    {
        return video_;
    }
};

class SharedSceneViewManager final
{
    std::mutex mutex_;
    std::unordered_map<obs_encoder_t*, std::weak_ptr<SharedSceneView>> entries_;

public:
    std::shared_ptr<SharedSceneView> Acquire(obs_encoder_t* encoder, obs_source_t* source)
    {
        if (!encoder || !source)
            return {};

        std::unique_lock<std::mutex> lock(mutex_);
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->second.expired())
                it = entries_.erase(it);
            else
                ++it;
        }

        auto it = entries_.find(encoder);
        if (it != entries_.end()) {
            auto entry = it->second.lock();
            if (entry) {
                lock.unlock();
                if (!entry->SetSource(source)) {
                    blog(LOG_ERROR, TAG "Could not update the shared output scene.");
                    return {};
                }
                return entry;
            }
            entries_.erase(it);
        }

        if (obs_encoder_active(encoder)) {
            blog(LOG_ERROR, TAG "Shared video encoder is active without a registered scene view.");
            return {};
        }

        auto entry = std::make_shared<SharedSceneView>(encoder);
        if (!entry->Initialize(source)) {
            lock.unlock();
            entry.reset();
            blog(LOG_ERROR, TAG "Could not create the shared output scene view.");
            return {};
        }

        obs_encoder_set_video(encoder, entry->Video());
        if (obs_encoder_parent_video(encoder) != entry->Video()) {
            lock.unlock();
            entry.reset();
            blog(LOG_ERROR, TAG "Could not bind the shared scene view to the video encoder.");
            return {};
        }

        entries_[encoder] = entry;
        return entry;
    }
};

static SharedSceneViewManager& GetSharedSceneViewManager()
{
    static SharedSceneViewManager manager;
    return manager;
}

class IOBSOutputEventHanlder
{
public:
    virtual void OnStarting() {}
    static void OnOutputStarting(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnStarting();
    }

    virtual void OnStarted() {}
    static void OnOutputStarted(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnStarted();
    }

    virtual void OnStopping() {}
    static void OnOutputStopping(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnStopping();
    }
   
    virtual void OnStopped(int) {}
    static void OnOutputStopped(void* x, calldata_t* param)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnStopped(calldata_int(param, "code"));
    }

    virtual void OnReconnect() {}
    static void OnOutputReconnect(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnReconnect();
    }

    virtual void OnReconnected() {}
    static void OnOutputReconnected(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->OnReconnected();
    }

    virtual void onDeactive() {}
    static void OnOutputDeactive(void* x, calldata_t*)
    {
        auto thiz = static_cast<IOBSOutputEventHanlder*>(x);
        thiz->onDeactive();
    }

    void SetMeAsHandler(obs_output_t* output)
    {
        auto outputSignal = obs_output_get_signal_handler(output);
        if (outputSignal)
        {
            signal_handler_connect(outputSignal, "starting", &IOBSOutputEventHanlder::OnOutputStarting, this);
            signal_handler_connect(outputSignal, "start", &IOBSOutputEventHanlder::OnOutputStarted, this);
            signal_handler_connect(outputSignal, "reconnect", &IOBSOutputEventHanlder::OnOutputReconnect, this);
            signal_handler_connect(outputSignal, "reconnect_success", &IOBSOutputEventHanlder::OnOutputReconnected, this);
            signal_handler_connect(outputSignal, "stopping", &IOBSOutputEventHanlder::OnOutputStopping, this);
            signal_handler_connect(outputSignal, "deactivate", &IOBSOutputEventHanlder::OnOutputDeactive, this);
            signal_handler_connect(outputSignal, "stop", &IOBSOutputEventHanlder::OnOutputStopped, this);
        }
    }

    void DisconnectSignals(obs_output_t* output)
    {
        auto outputSignal = obs_output_get_signal_handler(output);
        if (outputSignal)
        {
            signal_handler_disconnect(outputSignal, "starting", &IOBSOutputEventHanlder::OnOutputStarting, this);
            signal_handler_disconnect(outputSignal, "start", &IOBSOutputEventHanlder::OnOutputStarted, this);
            signal_handler_disconnect(outputSignal, "reconnect", &IOBSOutputEventHanlder::OnOutputReconnect, this);
            signal_handler_disconnect(outputSignal, "reconnect_success", &IOBSOutputEventHanlder::OnOutputReconnected, this);
            signal_handler_disconnect(outputSignal, "stopping", &IOBSOutputEventHanlder::OnOutputStopping, this);
            signal_handler_disconnect(outputSignal, "deactivate", &IOBSOutputEventHanlder::OnOutputDeactive, this);
            signal_handler_disconnect(outputSignal, "stop", &IOBSOutputEventHanlder::OnOutputStopped, this);
        }
    }
};


class PushWidgetImpl : public PushWidget, public IOBSOutputEventHanlder
{
    std::string targetid_;
    OutputTargetConfigPtr config_;

    QToolButton* btn_ = 0;
    QLabel* name_ = 0;
    QLabel* msg_ = 0;
    QLabel* status_dot_ = 0;
    QAction* enabled_action_ = nullptr;
    QLabel* network_msg_ = nullptr;

    using clock = StatsClock;
    clock::time_point begin_time_;
    OutputStatsTracker stats_tracker_;
    QTimer* timer_ = nullptr;
    QAction* remove_action_ = nullptr;

    obs_output_t* output_ = 0;
    // Owned reference to the service handed to output_ (the output itself only keeps a weak back-pointer).
    obs_service_t* service_ = 0;
    bool using_main_video_encoder_ = false;
    bool using_main_audio_encoder_ = false;
    std::shared_ptr<SharedSceneView> scene_view_;
    bool isUseDelay_ = false;
    std::atomic_bool isStarting_ = false;

    bool isConnecting_ = false;
    bool isReconnecting_ = false;
    int lastErrorCode_ = 0;

    // Registered under the stable target id (not the display name) so key
    // bindings survive renames. Their description label is set once at
    // registration time and won't update if the target is renamed later.
    obs_hotkey_id startHotkeyId_ = OBS_INVALID_HOTKEY_ID;
    obs_hotkey_id stopHotkeyId_ = OBS_INVALID_HOTKEY_ID;

    QAction* GetDeleteAction() override {
        return remove_action_;
    }

    bool PrepareOutputService()
    {
        if (!output_) {
            blog(LOG_ERROR, TAG "Prepare output service before output object is created.");
            return false;
        }

        // The output is rebuilt per start, so no service should be left over.
        // Freeing one here would be unsafe: libobs ignores
        // obs_output_set_service(output, nullptr), so the output would keep a
        // dangling pointer into the freed service.
        if (service_) {
            blog(LOG_ERROR, TAG "Stale service object before creating a new one.");
            return false;
        }

        // Auto-release: obs_service_create keeps its own reference and every
        // early return below would otherwise leak this one.
        OBSDataAutoRelease conf = obs_data_create_from_json(config_->serviceParam.dump().c_str());

        auto protocolInfo = GetProtocolInfos()->GetInfo(config_->protocol.c_str());
        assert(protocolInfo);
        if (!protocolInfo) {
        	blog(LOG_ERROR, TAG "Invalid protocol \"%s\", maybe broken config file.", config_->protocol.c_str());
        	return false;
        }
        auto service_id = protocolInfo->serviceId;

        if (!conf)
            return false;
        
        // We own this reference. The output only keeps a weak back-pointer,
        // which obs_output_destroy() clears again.
        obs_service_t* service = obs_service_create(service_id, "multi-output-service", conf, nullptr);
        if (!service)
            return false;
        obs_output_set_service(output_, service);
        service_ = service;

        return true;
    }


    // Only valid once output_ is gone: destroying the output is what clears the
    // service's back-pointer, so freeing it earlier leaves a dangling pointer.
    bool ReleaseOutputService()
    {
        if (!service_)
            return true;

        obs_service_release(service_);
        service_ = nullptr;
        return true;
    }


    bool PrepareEncoderSource() {
        if (!output_) {
            blog(LOG_ERROR, TAG "Prepare output scene before output object is created.");
            return false;
        }

        if (!using_main_video_encoder_) {
            auto venc = obs_output_get_video_encoder(output_);
            if (!venc) {
                blog(LOG_ERROR, TAG "Prepare output scene before encoder is created.");
                return false;
            }
            auto videoConfig = FindById(GlobalMultiOutputConfig().videoConfig, config_->videoConfig.value_or(""));

            if (!videoConfig || !videoConfig->outputScene.has_value()) {
                obs_encoder_set_video(venc, obs_get_video());
            } else {
                auto sceneName = *videoConfig->outputScene;
                OBSSourceAutoRelease scene = obs_get_source_by_name(sceneName.c_str());
                if (scene == nullptr) {
                    blog(LOG_ERROR, TAG "Output scene is not found.");
                    return false;
                }
                scene_view_ = GetSharedSceneViewManager().Acquire(venc, scene);
                if (!scene_view_)
                    return false;
            }
        }

        if (!using_main_audio_encoder_) {
            auto aenc = obs_output_get_audio_encoder(output_, 0);
            if (!aenc) {
                blog(LOG_ERROR, TAG "Prepare output scene before encoder is created.");
                return false;
            }
            obs_encoder_set_audio(aenc, obs_get_audio());

            // Set other audio tracks
            auto audioConfig = FindById(GlobalMultiOutputConfig().audioConfig, config_->audioConfig.value_or(""));
            if (audioConfig) {
                for (auto& track : audioConfig->audioTracks) {
                    auto enc = obs_output_get_audio_encoder(output_, track->output_track);
                    if (enc) {
                        obs_encoder_set_audio(enc, obs_get_audio());
                    }
                }
            }
        }
        
        return true;
    }


    bool ReleaseOutputSceneView() {
        scene_view_.reset();
        return true;
    }


    std::string VideoEncoderName() {
        return "multi-rtmp-venc" + config_->videoConfig.value_or("");
    }

    std::string AudioEncoderName(int track) {
        return "multi-rtmp-aenc" + config_->audioConfig.value_or("") + "-track-idx-" + std::to_string(track);
    }

    std::optional<std::tuple<int, int>> ParseResolution(const std::optional<std::string>& res) {
        if (!res.has_value())
            return std::nullopt;
        std::regex res_pattern(R"__(\s*(\d{1,5})\s*x\s*(\d{1,5})\s*)__");
        std::smatch match;
        if (std::regex_match(*res, match, res_pattern))
        {
            auto width = std::stoi(match[1].str());
            auto height = std::stoi(match[2].str());
            return {{ width, height }};
        }

        return std::nullopt;
    }

    OBSEncoder GetVideoEncoder() {
        auto config_id = config_->videoConfig.value_or(OBS_STREAMING_ENC_PLACEHOLDER);
        if (config_id == "" || config_id == OBS_STREAMING_ENC_PLACEHOLDER) {
            OBSOutputAutoRelease stream_output = obs_frontend_get_streaming_output();
            OBSEncoder enc = obs_output_get_video_encoder(stream_output);
            using_main_video_encoder_ = true;
            return enc.Get();
        } else if (config_id == OBS_RECORDING_ENC_PLACEHOLDER) {
            OBSOutputAutoRelease stream_output = obs_frontend_get_recording_output();
            OBSEncoder enc = obs_output_get_video_encoder(stream_output);
            using_main_video_encoder_ = true;
            return enc.Get();
        } else {
            OBSEncoderAutoRelease enc = obs_get_encoder_by_name(VideoEncoderName().c_str());
            if (!enc) {
                auto& global = GlobalMultiOutputConfig();
                auto videoConfig = FindById(global.videoConfig, config_id);
                if (videoConfig) {
                    OBSDataAutoRelease settings = obs_data_create_from_json(videoConfig->encoderParams.dump().c_str());
                    enc = obs_video_encoder_create(videoConfig->encoderId.c_str(), VideoEncoderName().c_str(), settings, nullptr);
                    if (enc) {
                        auto wh = ParseResolution(videoConfig->resolution);
                        if (wh.has_value()) {
                            obs_encoder_set_gpu_scale_type(enc, obs_scale_type::OBS_SCALE_BICUBIC);
                            auto [w, h] = *wh;
                            obs_encoder_set_scaled_size(enc, w, h);
                        }
                        obs_encoder_set_frame_rate_divisor(enc, videoConfig->fpsDenumerator);
                    }
                } else {
                    assert(false && "No video encoder config found with specified id.");
                    blog(LOG_ERROR, TAG "Load video encoder config failed for %s. Sharing with main output.", config_->name.c_str());
                    config_->videoConfig = OBS_STREAMING_ENC_PLACEHOLDER;
                    return GetVideoEncoder();
                }
            }

            using_main_video_encoder_ = false;
            return enc.Get();
        }
    }

    OBSEncoder GetAudioEncoder(int trackIdx = 0, std::optional<int> mixerId = std::nullopt) {
        auto config_id = config_->audioConfig.value_or(OBS_STREAMING_ENC_PLACEHOLDER);
        if (config_id == "" || config_id == OBS_STREAMING_ENC_PLACEHOLDER) {
            OBSOutputAutoRelease stream_output = obs_frontend_get_streaming_output();
            OBSEncoder enc = obs_output_get_audio_encoder(stream_output, 0);
            using_main_audio_encoder_ = true;
            return enc.Get();
        } else if (config_id == OBS_RECORDING_ENC_PLACEHOLDER) {
            OBSOutputAutoRelease stream_output = obs_frontend_get_recording_output();
            OBSEncoder enc = obs_output_get_audio_encoder(stream_output, 0);
            using_main_audio_encoder_ = true;
            return enc.Get();
        } else {
            OBSEncoderAutoRelease enc = obs_get_encoder_by_name(AudioEncoderName(trackIdx).c_str());
            if (!enc) {
                auto& global = GlobalMultiOutputConfig();
                auto audioConfigId = *config_->audioConfig;
                auto audioConfig = FindById(global.audioConfig, audioConfigId);
                if (audioConfig) {
                    OBSDataAutoRelease settings = obs_data_create_from_json(audioConfig->encoderParams.dump().c_str());

                    // If we were provided with a mixerId, override the audioConfig's mixerId with it
                    int defaultMixerId = audioConfig->mixerId;
                    if (auto overrideMixerId = mixerId) {
                        defaultMixerId = *overrideMixerId;
                    }

                    enc = obs_audio_encoder_create(audioConfig->encoderId.c_str(), AudioEncoderName(trackIdx).c_str(), settings, defaultMixerId, nullptr);
                } else {
                    assert(false && "No audio encoder config found with specified id.");
                    blog(LOG_ERROR, TAG "Load audio encoder config failed for %s. Sharing with main output.", config_->name.c_str());
                    config_->audioConfig = OBS_STREAMING_ENC_PLACEHOLDER;
                    return GetAudioEncoder();
                }
            }
            
            using_main_audio_encoder_ = false;
            return enc.Get();
        }
    }

    bool PrepareOutputEncoders()
    {
        if (!output_) {
            blog(LOG_ERROR, TAG "Prepare output encoder before output object is created.");
            return false;
        }

        auto& global = GlobalMultiOutputConfig();

        // main output
        OBSOutput mainOutput = obs_frontend_get_streaming_output();
        OBSOutput recordingOutput =  obs_frontend_get_recording_output();

        obs_output_release(mainOutput);
        obs_output_release(recordingOutput);

        OBSEncoder venc = GetVideoEncoder();
        OBSEncoder aenc = GetAudioEncoder();

        std::vector<std::tuple<int, OBSEncoder>> additionalTracks;
        if (auto audioConfigId = config_->audioConfig) {
            auto audioConfig = FindById(global.audioConfig, *audioConfigId);

            if (!audioConfig) {
                blog(LOG_ERROR, TAG "Load audio encoder config failed for %s. Could not determine additional tracks.", config_->name.c_str());
            } else {
                additionalTracks.reserve(audioConfig->audioTracks.size());
                for (auto& track : audioConfig->audioTracks) {
                    OBSEncoder enc = GetAudioEncoder(track->output_track, track->mixer_track);
                    if (enc) {
                        // Record the output track index and the encoder for later when we set the encoders on the output
                        additionalTracks.push_back({ track->output_track, enc });
                    }
                }
            }
        }

        if (!aenc || !venc) {
            auto msgbox = new QMessageBox(QMessageBox::Icon::Critical, 
                obs_module_text("Notice.Title"), 
                obs_module_text("Notice.GetEncoder"),
                QMessageBox::StandardButton::Ok,
                this
                );
            msgbox->exec();
            return false;
        }

        // set_*_encoder() addrefs internally
        obs_output_set_audio_encoder(output_, aenc, 0);
        for (auto& track : additionalTracks) {
            obs_output_set_audio_encoder(output_, std::get<1>(track), std::get<0>(track));
        }
        obs_output_set_video_encoder(output_, venc);

        return true;
    }



    bool ReleaseOutput()
    {
        if (output_) {
            DisconnectSignals(output_);

            // failback: check if the output is still active and force stop it if necessary
            if (obs_output_active(output_))
                obs_output_force_stop(output_);

            // obs_output_destroy() clears the service's back-pointer
            obs_output_release(output_);
            output_ = nullptr;
        }

        // Safe here: the output that referenced the service is gone by now.
        ReleaseOutputService();

        // The output is gone; other targets may still hold the shared view.
        ReleaseOutputSceneView();

        return true;
    }


    void UpdateStreamStatus()
    {
        if (!output_ || isReconnecting_ || !IsRunning())
            return;

        const auto now = clock::now();
        const auto stats = ReadStats(stats_tracker_, output_, now);
        ShowStats(msg_, network_msg_, status_dot_, stats, now - begin_time_);
    }

    void UpdateStatusDot(bool stopped = false)
    {
        if (isConnecting_ || isReconnecting_)
            SetStatusDot(status_dot_, StreamHealth::Warning);
        else if (!stopped && IsRunning())
            SetStatusDot(status_dot_, StreamHealth::Healthy);
        else
            SetStatusDot(status_dot_, lastErrorCode_ ? StreamHealth::Error : StreamHealth::Inactive);
    }

    OBS_MULTI_RTMP_DEFINE_WEAK_THIS()

    template <typename Task>
    void RunInUIThread(Task&& task)
    {
        auto weakThis = GetWeakThis();
        if (!GetGlobalService().RunInUIThread([weakThis, task = std::forward<Task>(task)]() mutable {
            auto self = weakThis.Get();
            if (!self) {
                blog(LOG_WARNING, TAG "Skipping UI callback for a destroyed push widget.");
                return;
            }
            task();
        })) {
            blog(LOG_WARNING, TAG "Could not schedule push widget callback on the UI thread.");
        }
    }

public:
    PushWidgetImpl(const std::string& targetid, QWidget* parent = 0)
        : QWidget(parent)
        , targetid_(targetid)
    {
        QObject::setObjectName("push-widget");

        auto& global = GlobalMultiOutputConfig();
        config_ = FindById(global.targets, targetid_);
        if (!config_)
            return;

        timer_ = new QTimer(this);
        timer_->setInterval(std::chrono::milliseconds(1000));
        QObject::connect(timer_, &QTimer::timeout, [this]() {
            UpdateStreamStatus();
        });

        auto layout = new QGridLayout(this);
        layout->setContentsMargins(4, 2, 4, 2);
        layout->setHorizontalSpacing(4);
        layout->setVerticalSpacing(2);
        layout->setColumnStretch(2, 1);

        layout->addWidget(status_dot_ = new QLabel(this), 0, 0);
        status_dot_->setFixedWidth(12);
        SetStatusDot(status_dot_, StreamHealth::Inactive);

        layout->addWidget(name_ = new QLabel(obs_module_text("NewStreaming"), this), 0, 1);
        name_->setTextFormat(Qt::PlainText);
        name_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        name_->setMinimumWidth(64);
        name_->setStyleSheet("font-weight: bold;");

        layout->addWidget(msg_ = new QLabel(u8"", this), 0, 2);
        msg_->setTextFormat(Qt::PlainText);
        msg_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

        layout->addWidget(btn_ = new QToolButton(this), 0, 3);
        btn_->setText(QString(QChar(0x25B6)));
        btn_->setToolTip(obs_module_text("Btn.Start"));
        btn_->setAccessibleName(obs_module_text("Btn.Start"));
        btn_->setFixedSize(28, 24);
        QObject::connect(btn_, &QToolButton::clicked, [this]() {
            StartStop();
        });

        auto menuButton = new QToolButton(this);
        menuButton->setText(QString(QChar(0x22EF)));
        menuButton->setAccessibleName(obs_module_text("Btn.More"));
        menuButton->setFixedSize(28, 24);
        menuButton->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0px; height: 0px; }");
        menuButton->setPopupMode(QToolButton::InstantPopup);
        auto menu = new QMenu(menuButton);
        enabled_action_ = menu->addAction(obs_module_text("Target.EnabledShort"));
        enabled_action_->setCheckable(true);
        enabled_action_->setToolTip(obs_module_text("Target.Enabled"));
        menu->setToolTipsVisible(true);
        connect(enabled_action_, &QAction::triggered, this, [this](bool enabled) {
            SetEnabled(enabled);
        });
        menu->addSeparator();
        auto editAction = menu->addAction(obs_module_text("Btn.Edit"));
        remove_action_ = menu->addAction(obs_module_text("Btn.Delete"));
        menuButton->setMenu(menu);
        layout->addWidget(menuButton, 0, 4);

        QObject::connect(editAction, &QAction::triggered, this, [this]() {
            ShowEditDlg();
        });

        layout->addWidget(network_msg_ = new QLabel(this), 2, 1, 1, 4);
        new OutputRowFlow(this, layout, name_, msg_, network_msg_, btn_, menuButton);

        LoadConfig();
        UpdateStatusDot();

        auto startDesc = std::string(obs_module_text("Hotkey.StartTarget")) + " - " + config_->name;
        startHotkeyId_ = obs_hotkey_register_frontend(
            ("obs-multi-rtmp.start." + targetid_).c_str(),
            startDesc.c_str(),
            [](void* data, obs_hotkey_id, obs_hotkey_t*, bool pressed) {
                if (!pressed)
                    return;
                static_cast<PushWidgetImpl*>(data)->StartStreaming();
            },
            this
        );

        auto stopDesc = std::string(obs_module_text("Hotkey.StopTarget")) + " - " + config_->name;
        stopHotkeyId_ = obs_hotkey_register_frontend(
            ("obs-multi-rtmp.stop." + targetid_).c_str(),
            stopDesc.c_str(),
            [](void* data, obs_hotkey_id, obs_hotkey_t*, bool pressed) {
                if (!pressed)
                    return;
                static_cast<PushWidgetImpl*>(data)->StopStreaming();
            },
            this
        );
    }

    ~PushWidgetImpl()
    {
        if (startHotkeyId_ != OBS_INVALID_HOTKEY_ID)
            obs_hotkey_unregister(startHotkeyId_);
        if (stopHotkeyId_ != OBS_INVALID_HOTKEY_ID)
            obs_hotkey_unregister(stopHotkeyId_);

        ReleaseOutput();
    }


    void StartStreaming() override {
        bool expected = false;
        if (IsRunning() || !isStarting_.compare_exchange_strong(expected, true))
            return;

        auto resetStarting = finally([this] { isStarting_ = false; });

        if (!config_->enabled) {
            SetMsg(obs_module_text("Status.Disabled"));
            return;
        }

        // recreate output
        ReleaseOutput();

        if (output_ == nullptr)
        {
            OBSDataAutoRelease output_settings = obs_data_create_from_json(config_->outputParam.dump().c_str());

            auto protocolInfo = GetProtocolInfos()->GetInfo(config_->protocol.c_str());
            assert(protocolInfo);
            if (!protocolInfo) {
	        	blog(LOG_ERROR, TAG "Invalid protocol \"%s\", maybe broken config file.", config_->protocol.c_str());
	        	protocolInfo = GetProtocolInfos()->GetList();
	        }
            auto output_id = protocolInfo->outputId;

            blog(LOG_DEBUG, "Streaming to output: %s", output_id);

            output_ = obs_output_create(output_id, "multi-output", output_settings, nullptr);
            if (!output_) {
                SetMsg(obs_module_text("Error.StartOutput"));
                SetStatusDot(status_dot_, StreamHealth::Error);
                return;
            }
            SetMeAsHandler(output_);
        }

        if (output_) {
            isUseDelay_ = false;

            auto profileConfig = obs_frontend_get_profile_config();
            if (profileConfig) {
                bool useDelay = config_get_bool(profileConfig, "Output", "DelayEnable");
                bool preserveDelay = config_get_bool(profileConfig, "Output", "DelayPreserve");
                int delaySec = config_get_int(profileConfig, "Output", "DelaySec");
                obs_output_set_delay(output_,
                    useDelay ? delaySec : 0,
                    preserveDelay ? OBS_OUTPUT_DELAY_PRESERVE : 0
                );

                if (useDelay && delaySec > 0)
                    isUseDelay_ = true;
            }
        }

        if (!PrepareOutputService())
        {
            SetMsg(obs_module_text("Error.CreateRtmpService"));
            return;
        }

        if (!PrepareOutputEncoders())
        {
            SetMsg(obs_module_text("Error.CreateEncoder"));
            return;
        }

        if (!PrepareEncoderSource())
        {
            SetMsg(obs_module_text("Error.SceneNotExist"));
            return;
        }

        if (!obs_output_start(output_))
        {
            ReleaseOutput();
            SetMsg(obs_module_text("Error.StartOutput"));
            return;
        }

        // Start is asynchronous: keep the flag set until OnStarted()/OnStopped() clears it.
        resetStarting.Dismiss();
    }

    void StopStreaming() override {
        if (!IsRunning())
            return;
        
        bool useForce = false;
        if (isUseDelay_) {
            auto res = QMessageBox(QMessageBox::Icon::Information,
                "?",
                obs_module_text("Ques.DropDelay"),
                QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                this
            ).exec();
            if (res == QMessageBox::Yes)
                useForce = true;
        }

        if (!useForce)
            obs_output_stop(output_);
        else
            obs_output_force_stop(output_);
    }
   
    void OnOBSEvent(obs_frontend_event ev) override
    {
        if (ev == obs_frontend_event::OBS_FRONTEND_EVENT_EXIT
            || ev == obs_frontend_event::OBS_FRONTEND_EVENT_PROFILE_CHANGED
            || ev == obs_frontend_event::OBS_FRONTEND_EVENT_PROFILE_LIST_CHANGED
        ) {
            Stop();
        } else if (ev == obs_frontend_event::OBS_FRONTEND_EVENT_STREAMING_STARTING) {
            if (!IsRunning() && config_->syncStart) {
                StartStop();
            }
        } else if (ev == obs_frontend_event::OBS_FRONTEND_EVENT_STREAMING_STOPPING) {
            if (IsRunning() && config_->syncStop) {
                StartStop();
            }
        }
    }

    void LoadConfig()
    {
        name_->setText(QString::fromUtf8(config_->name));
        name_->setToolTip(name_->text());
        enabled_action_->setChecked(config_->enabled);
        if (!IsRunning() && !isStarting_) {
            SetPrimaryAction(false);
            SetMsg(obs_module_text(config_->enabled ? "Stats.Inactive" : "Status.Disabled"));
        }
    }

    void ResetInfo()
    {
        stats_tracker_ = {};
        if (output_ && IsRunning())
            ReadStats(stats_tracker_, output_, clock::now());
        network_msg_->hide();
        network_msg_->clear();
        network_msg_->setToolTip({});
        network_msg_->setStyleSheet({});
    }

    bool IsRunning() override
    {
        return output_ != nullptr && obs_output_active(output_);
    }

    bool IsBusy() override { return isStarting_ || isReconnecting_ || IsRunning(); }

    bool GetEnabled() override { return config_->enabled; }

    void SetEnabled(bool enabled) override
    {
        if (IsBusy()) {
            enabled_action_->setChecked(config_->enabled);
            return;
        }
        config_->enabled = enabled;
        LoadConfig();
        SaveMultiOutputConfig();
        UpdateStatusDot();
    }

    void StartStop()
    {
        if (IsRunning())
        {
            StopStreaming();
            return;
        }

        StartStreaming();
    }

    void Stop()
    {
        if (IsRunning())
        {
            obs_output_force_stop(output_);
        }
    }

    bool ShowEditDlg() override
    {
        std::unique_ptr<EditOutputWidget> dlg{ createEditOutputWidget(targetid_, (QMainWindow*)obs_frontend_get_main_window()) };

        if (dlg->exec() == QDialog::DialogCode::Accepted)
        {
            SaveMultiOutputConfig();
            LoadConfig();
            return true;
        }
        else
            return false;
    }

    void SetMsg(QString msg)
    {
        msg_->setText(msg);
        msg_->setToolTip(msg);
    }

    void SetPrimaryAction(bool running)
    {
        const auto text = QString(QChar(running ? 0x25A0 : 0x25B6));
        const auto tooltip = obs_module_text(running ? "Status.Stop" : "Btn.Start");
        btn_->setText(text);
        btn_->setToolTip(tooltip);
        btn_->setAccessibleName(tooltip);
        btn_->setEnabled(running || config_->enabled);
        enabled_action_->setEnabled(!running);
        remove_action_->setEnabled(!running);
    }

    // obs logical
    void OnStarting() override
    {
        RunInUIThread([this]() {
            begin_time_ = clock::now();
            isConnecting_ = true;
            isReconnecting_ = false;
            lastErrorCode_ = 0;
            SetPrimaryAction(true);
            SetMsg(obs_module_text("Status.Connecting"));
            UpdateStatusDot();
        });
    }

    void OnStarted() override
    {
        RunInUIThread([this]() {
            isStarting_ = false;
            isConnecting_ = false;
            isReconnecting_ = false;
            SetPrimaryAction(true);
            SetMsg(obs_module_text("Status.Streaming"));

            ResetInfo();
            timer_->start();
            UpdateStatusDot();
        });
    }

    void OnReconnect() override
    {
        RunInUIThread([this]() {
            timer_->stop();
            isReconnecting_ = true;
            ResetInfo();

            SetPrimaryAction(true);
            SetMsg(obs_module_text("Status.Reconnecting"));
            UpdateStatusDot();
        });
    }

    void OnReconnected() override
    {
        RunInUIThread([this]() {
            isReconnecting_ = false;
            SetPrimaryAction(true);
            SetMsg(obs_module_text("Status.Streaming"));

            ResetInfo();
            timer_->start();
            UpdateStatusDot();
        });
    }

    void OnStopping() override
    {
        RunInUIThread([this]() {
            timer_->stop();

            SetPrimaryAction(true);
            SetMsg(obs_module_text("Status.Stopping"));
            SetStatusDot(status_dot_, StreamHealth::Warning);
        });
    }

    void OnStopped(int code) override
    {
        RunInUIThread([this, code]() {
            ReleaseOutputSceneView();

            isStarting_ = false;
            isConnecting_ = false;
            isReconnecting_ = false;
            lastErrorCode_ = code;
            ResetInfo();
            timer_->stop();

            SetPrimaryAction(false);

            switch(code)
            {
                case 0:
                    SetMsg(obs_module_text(config_->enabled ? "Stats.Inactive" : "Status.Disabled"));
                    break;
                case -1:
                    SetMsg(obs_module_text("Error.WrongRTMPUrl"));
                    break;
                case -2:
                    SetMsg(obs_module_text("Error.ServerConnect"));
                    break;
                case -3:
                    SetMsg(obs_module_text("Error.ServerHandshake"));
                    break;
                case -4:
                    SetMsg(obs_module_text("Error.ServerRefuse"));
                    break;
                default:
                    SetMsg(obs_module_text("Error.Unknown"));
                    break;
            }

            UpdateStatusDot(true);
        });
    }
};

class MainOutputStatsWidgetImpl : public MainOutputStatsWidget
{
public:
    explicit MainOutputStatsWidgetImpl(QWidget* parent = 0)
        : QWidget(parent)
    {
        setObjectName("main-output-stats-widget");

        auto layout = new QGridLayout(this);
        layout->setContentsMargins(4, 2, 4, 2);
        layout->setHorizontalSpacing(4);
        layout->setVerticalSpacing(2);
        layout->setColumnStretch(2, 1);

        layout->addWidget(status_dot_ = new QLabel(this), 0, 0);
        status_dot_->setFixedWidth(12);
        SetStatusDot(status_dot_, StreamHealth::Inactive);

        auto name = new QLabel(QString::fromUtf8(obs_module_text("Stats.MainOutput")), this);
        name->setStyleSheet("font-weight: bold;");
        layout->addWidget(name, 0, 1);

        layout->addWidget(msg_ = new QLabel(QString::fromUtf8(obs_module_text("Stats.Inactive")), this), 0, 2);
        msg_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

        auto badge = new QLabel(QString::fromUtf8(obs_module_text("Stats.MainBadge")), this);
        badge->setStyleSheet("color: #888888; font-size: 10px;");
        layout->addWidget(badge, 0, 3);

        layout->addWidget(network_msg_ = new QLabel(this), 2, 1, 1, 3);
        badge->setFixedWidth(badge->sizeHint().width() + 4);
        name->setMinimumHeight(24);
        new OutputRowFlow(this, layout, name, msg_, network_msg_, badge);

        timer_ = new QTimer(this);
        timer_->setInterval(std::chrono::milliseconds(1000));
        QObject::connect(timer_, &QTimer::timeout, [this]() {
            UpdateStreamStatus();
        });
    }

    void OnOBSEvent(obs_frontend_event ev) override
    {
        if (ev == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
            timer_->start();
            UpdateStreamStatus();
        } else if (ev == OBS_FRONTEND_EVENT_EXIT) {
            timer_->stop();
        }
    }

private:
    void ResetInactive()
    {
        active_ = false;
        observed_output_ = nullptr;
        stats_tracker_.Reset(StatsClock::now());
        msg_->setText(QString::fromUtf8(obs_module_text("Stats.Inactive")));
        msg_->setToolTip({});
        network_msg_->setToolTip({});
        network_msg_->hide();
        network_msg_->clear();
        network_msg_->setStyleSheet("");
        SetStatusDot(status_dot_, StreamHealth::Inactive);
    }

    void UpdateStreamStatus()
    {
        OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
        if (!output || !obs_output_active(output)) {
            if (active_)
                ResetInactive();
            return;
        }

        const auto now = StatsClock::now();
        if (!active_ || observed_output_ != output) {
            active_ = true;
            observed_output_ = output;
            begin_time_ = now;
            stats_tracker_ = {};
        }

        if (obs_output_reconnecting(output)) {
            stats_tracker_ = {};
            msg_->setText(obs_module_text("Status.Reconnecting"));
            msg_->setToolTip(msg_->text());
            network_msg_->hide();
            network_msg_->clear();
            network_msg_->setToolTip({});
            SetStatusDot(status_dot_, StreamHealth::Warning);
            return;
        }

        const auto stats = ReadStats(stats_tracker_, output, now);
        if (stats.counters_reset)
            begin_time_ = now;
        ShowStats(msg_, network_msg_, status_dot_, stats, now - begin_time_);
    }

    QLabel* status_dot_ = 0;
    QLabel* msg_ = 0;
    QLabel* network_msg_ = 0;
    QTimer* timer_ = 0;
    OutputStatsTracker stats_tracker_;
    StatsClock::time_point begin_time_;
    obs_output_t* observed_output_ = nullptr;
    bool active_ = false;
};

PushWidget* createPushWidget(const std::string& targetid, QWidget* parent) {
    return new PushWidgetImpl(targetid, parent);
}

MainOutputStatsWidget* createMainOutputStatsWidget(QWidget* parent) {
    return new MainOutputStatsWidgetImpl(parent);
}
