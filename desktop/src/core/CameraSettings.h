#pragma once

#include <QList>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

/// A setting the payload keeps, written with PARAM_EXT_SET and read with PARAM_EXT_REQUEST_READ
/// (values in docs/protocol/orus-l.md).
struct CameraSetting {
    struct Option {
        int value;
        QString label;
    };

    /// The param_id.
    QString id;
    QString title;
    /// A switch (on/off values), a menu of options, or a slider sent when let go (max > min).
    bool toggle = false;
    int on = 2;
    int off = 3;
    QList<Option> options;
    int min = 0;
    int max = 0;
    int step = 1;
    QString unit;
    QString note;
    /// The other setting this one depends on: hidden while that one has none of these values.
    QString conditionId;
    QList<int> conditionValues;
    /// Newer payload software has this setting instead: hidden once that one answers.
    QString replacedBy;

    bool isRange() const { return max > min; }
    CameraSetting onlyWhen(const char* id, QList<int> values) const;
    CameraSetting replacedWith(const QString& id) const;
    /// Whether to show it, given what the payload answered. An unread condition hides nothing:
    /// through Herelink reads may go unanswered while changes still apply.
    bool applies(const QVariantMap& values) const;
    /// The option's name, or the number of one we have no name for.
    QString label(int value) const;
};

/// What a settings page's reads brought. A value that follows a change made here is its
/// acknowledgement, which says nothing about reads.
class SettingReads {
public:
    void start(const QStringList& ids);
    void wrote(const QString& id) { written_.insert(id); }
    void arrived(const QString& id);
    const QStringList& ids() const { return ids_; }
    /// Those still to ask for.
    QStringList missing() const;
    /// Not one was answered: reads do not get through (Herelink's forwarding, 2026-12-21).
    bool silent() const;

private:
    QStringList ids_;
    QSet<QString> answered_;
    QSet<QString> written_;
};

struct CameraSettingSection {
    QString id;
    QString title;
    QList<CameraSetting> settings;
    QString footer;
};

/// The settings the app shows, grouped as on the settings screen.
namespace CameraSettingsCatalog {

enum Page { CameraPage = 0, ThermalPage = 1, GimbalPage = 2, ControllerPage = 3, MapPage = 4 };

/// The range finder's rate (imago_lrf_set_mode), shown as asked until read back.
inline const QString kRangeFinderMode = QStringLiteral("LRF_MODE");

/// Whose mode commands the gimbal obeys; new in payload software v307.54, which dropped GB_MODE
/// (the mode is on the gimbal rail either way).
inline const QString kControlFlags = QStringLiteral("GB_FW_FLAG");

QStringList pageTitles();
QList<CameraSettingSection> sections(int page);
QStringList ids(int page);
/// For QML: [{id, title, footer, settings: [{id, title, note, toggle, on, off, range, min, max,
/// step, unit, options: [{value, label}]}]}].
QVariantList sectionsVariant(int page);
/// Stream bitrates offered, bit/s.
QList<int> bitrates();

} // namespace CameraSettingsCatalog
