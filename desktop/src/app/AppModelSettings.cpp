#include "app/AppModel.h"

#include "core/CameraSettings.h"

// The payload's settings: reading a page, what to show of it, and Auto Speed (iOS:
// App/AppModel+Settings.swift).

namespace {

constexpr int kReadAttempts = 3;
constexpr int kReadWaitMs = 1500;

} // namespace

void AppModel::loadSettings(int page) {
    const QStringList ids = CameraSettingsCatalog::ids(page);
    if (!session_ || ids.isEmpty()) {
        return;
    }
    settingReads_.start(ids);
    unansweredSettings_.removeIf([&ids](const QString& id) { return ids.contains(id); });
    settingsSilent_ = false;
    settingReadsLeft_ = kReadAttempts;
    emit settingReadsChanged();
    refreshHiddenSettings();
    continueSettingsRead();
}

void AppModel::continueSettingsRead() {
    const QStringList missing = settingReads_.missing();
    if (!missing.isEmpty() && settingReadsLeft_ > 0) {
        --settingReadsLeft_;
        readCameraSettings(missing, false);
        settingReadsTimer_.start(kReadWaitMs);
        return;
    }
    for (const QString& id : settingReads_.ids()) {
        if (!cameraValues_.contains(id)) {
            unansweredSettings_.append(id);
        }
    }
    settingsSilent_ = settingReads_.silent();
    emit settingReadsChanged();
    refreshHiddenSettings();
}

void AppModel::resetSettingReads() {
    settingReadsTimer_.stop();
    settingReads_.start({});
    unansweredSettings_.clear();
    settingsSilent_ = false;
    emit settingReadsChanged();
    refreshHiddenSettings();
}

void AppModel::refreshHiddenSettings() {
    QStringList hidden;
    for (const int page : {CameraSettingsCatalog::CameraPage, CameraSettingsCatalog::ThermalPage,
                           CameraSettingsCatalog::GimbalPage}) {
        for (const CameraSettingSection& section : CameraSettingsCatalog::sections(page)) {
            for (const CameraSetting& setting : section.settings) {
                const bool lacking = !settingsSilent_ && unansweredSettings_.contains(setting.id) &&
                                     !cameraValues_.contains(setting.id);
                if (lacking || !setting.applies(cameraValues_)) {
                    hidden.append(setting.id);
                }
            }
        }
    }
    if (hidden != hiddenSettings_) {
        hiddenSettings_ = hidden;
        emit settingReadsChanged();
    }
}

void AppModel::setAutoSpeed(bool on) {
    if (!session_ || autoSpeedAsked_ >= 0) {
        return;
    }
    if (startWebRequest(session_->setAutoSpeed(on), WebRequest::AutoSpeed)) {
        autoSpeedAsked_ = on ? 1 : 0;
        emit webChanged();
    }
}
