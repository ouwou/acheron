#include "VoicePage.hpp"

#include "AudioPage.hpp"
#include "Core/Audio/IAudioBackend.hpp"
#include "Core/Audio/VolumeCurve.hpp"
#include "UI/AdvancedToggle.hpp"
#include "UI/GlobalHotkeys.hpp"
#include "UI/TalkKey.hpp"
#include "UI/VolumeMeter.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSlider>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace Acheron {
namespace UI {

namespace {

using Core::Audio::AudioDeviceInfo;
using Core::Audio::Sound;
using Core::Audio::VoiceSettings;
namespace VolumeCurve = Core::Audio::VolumeCurve;

constexpr int MIN_OPUS_BITRATE_KBPS = 8;
constexpr int MAX_OPUS_BITRATE_KBPS = 510;
constexpr int MAX_OPUS_COMPLEXITY = 10;
constexpr int MAX_PACKET_LOSS_PERCENT = 100;

// a key box that also takes a mouse button
class TalkKeyEdit : public QKeySequenceEdit
{
public:
    TalkKeyEdit(const TalkKey &talkKey, QWidget *parent) : QKeySequenceEdit(talkKey.key, parent), box(findChild<QLineEdit *>())
    {
        setToolTip(VoicePage::tr("Press a key here, or the middle mouse button or one on its side"));
        if (box) {
            box->installEventFilter(this);
            showButton(talkKey);
        }
    }

    std::function<void(const TalkKey &)> onButton;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == box && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)) {
            const TalkKey pressed = TalkKey::fromButton(static_cast<QMouseEvent *>(event)->button());
            if (!pressed.isEmpty()) {
                if (event->type() == QEvent::MouseButtonPress) {
                    clear();
                    showButton(pressed);
                    onButton(pressed);
                }
                return true; // on X11 the middle button would paste
            }
        }
        return QKeySequenceEdit::eventFilter(watched, event);
    }

private:
    void showButton(const TalkKey &talkKey)
    {
        if (talkKey.button != Qt::NoButton)
            box->setText(talkKey.buttonName());
    }

    QLineEdit *box;
};

QFormLayout *newForm()
{
    auto *form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setContentsMargins(0, 0, 0, 0);
    return form;
}

QSlider *addSlider(QFormLayout *form, QWidget *parent, const QString &label, int minimum, int maximum, int value, const std::function<QString(int)> &shown)
{
    auto *field = new QWidget(parent);
    auto *row = new QHBoxLayout(field);
    row->setContentsMargins(0, 0, 0, 0);
    auto *slider = new QSlider(Qt::Horizontal, field);
    slider->setRange(minimum, maximum);
    slider->setValue(value);
    row->addWidget(slider, 1);
    auto *valueLabel = new QLabel(shown(value), field);
    valueLabel->setMinimumWidth(valueLabel->fontMetrics().horizontalAdvance(shown(maximum)));
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(valueLabel);
    form->addRow(label, field);
    QObject::connect(slider, &QSlider::valueChanged, valueLabel, [valueLabel, shown](int chosen) { valueLabel->setText(shown(chosen)); });
    return slider;
}

QString percentText(int value)
{
    return QStringLiteral("%1%").arg(value);
}

QString plainNumber(int value)
{
    return QString::number(value);
}

void fillDeviceCombo(QComboBox *combo, const QList<AudioDeviceInfo> &devices, const QByteArray &chosen)
{
    combo->clear();
    combo->addItem(VoicePage::tr("Default"), QByteArray());
    for (const AudioDeviceInfo &device : devices)
        combo->addItem(device.description, device.id);
    combo->setCurrentIndex(qMax(0, combo->findData(chosen)));
}

QString soundTitle(Sound sound)
{
    switch (sound) {
    case Sound::UserJoin:
        return VoicePage::tr("User join");
    case Sound::UserLeave:
        return VoicePage::tr("User leave");
    case Sound::Disconnect:
        return VoicePage::tr("Disconnect");
    }
    return {};
}

QString problemText(Core::Audio::SoundFileProblem problem)
{
    switch (problem) {
    case Core::Audio::SoundFileProblem::NotWavMp3OrFlac:
        return VoicePage::tr("Pick a WAV, MP3 or FLAC file.");
    case Core::Audio::SoundFileProblem::TooBig:
        return VoicePage::tr("That file is over %1 MB.").arg(Core::Audio::MAX_SOUND_FILE_MB);
    case Core::Audio::SoundFileProblem::NotASound:
        return VoicePage::tr("That file can't be read as a sound.");
    case Core::Audio::SoundFileProblem::NotSaved:
        return VoicePage::tr("The sounds folder can't be written to.");
    }
    return {};
}

QLabel *restartNote(QWidget *parent)
{
    auto *note = new QLabel(VoicePage::tr("* Takes effect after a restart."), parent);
    QFont noteFont = note->font();
    noteFont.setItalic(true);
    if (noteFont.pointSize() > 1)
        noteFont.setPointSize(noteFont.pointSize() - 1);
    note->setFont(noteFont);
    return note;
}

} // namespace

VoicePage::VoicePage(QWidget *parent)
    : QWidget(parent), settings(VoiceSettings::load()), testBackend(Core::Audio::IAudioBackend::create())
{
    auto *layout = new QVBoxLayout(this);
    QFormLayout *form = newForm();
    layout->addLayout(form);

    form->addRow(tr("Backend *"), makeAudioBackendCombo(this));

    inputDevice = new QComboBox(this);
    form->addRow(tr("Input device"), inputDevice);
    outputDevice = new QComboBox(this);
    form->addRow(tr("Output device"), outputDevice);
    fillDevices();
    connect(testBackend.get(), &Core::Audio::IAudioBackend::devicesChanged, this, &VoicePage::fillDevices);
    connect(inputDevice, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        settings.inputDevice = inputDevice->itemData(index).toByteArray();
        testBackend->setInputDevice(settings.inputDevice);
        settings.saveAndApply();
    });
    connect(outputDevice, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        settings.outputDevice = outputDevice->itemData(index).toByteArray();
        settings.saveAndApply();
    });

    QSlider *inputGain = addSlider(form, this, tr("Input volume"), 0, VolumeCurve::MAX_POSITION, VolumeCurve::positionOf(settings.inputGain), percentText);
    connect(inputGain, &QSlider::valueChanged, this, [this](int position) {
        settings.inputGain = VolumeCurve::gainAt(position);
        testBackend->setInputGain(settings.inputGain);
        settings.saveAndApply();
    });
    QSlider *outputVolume = addSlider(form, this, tr("Output volume"), 0, VolumeCurve::MAX_POSITION, VolumeCurve::positionOf(settings.outputVolume), percentText);
    connect(outputVolume, &QSlider::valueChanged, this, [this](int position) {
        settings.outputVolume = VolumeCurve::gainAt(position);
        settings.saveAndApply();
    });
    auto *inputMode = new QComboBox(this);
    inputMode->addItem(tr("Voice activity"), false);
    inputMode->addItem(tr("Push to talk"), true);
    inputMode->setCurrentIndex(settings.pushToTalk ? 1 : 0);
    form->addRow(tr("Input mode"), inputMode);
    connect(inputMode, qOverload<int>(&QComboBox::activated), this, [this, inputMode](int index) {
        settings.pushToTalk = inputMode->itemData(index).toBool();
        updatePushToTalkRows();
        settings.saveAndApply();
    });

    sensitivity = addSlider(form, this, tr("Input sensitivity"), 0, VoiceSettings::MAX_VAD_THRESHOLD, settings.vadThreshold, plainNumber);
    connect(sensitivity, &QSlider::valueChanged, this, [this](int threshold) {
        settings.vadThreshold = threshold;
        testMeter->setThreshold(static_cast<float>(threshold));
        settings.saveAndApply();
    });

    testButton = new QPushButton(tr("Test"), this);
    testButton->setCheckable(true);
    testButton->setToolTip(tr("Shows how loud the microphone is against the sensitivity, without sending anything"));
    auto *meterField = new QWidget(this);
    auto *meterRow = new QHBoxLayout(meterField);
    meterRow->setContentsMargins(0, 0, 0, 0);
    testMeter = new VolumeMeter(meterField);
    testMeter->setThreshold(static_cast<float>(settings.vadThreshold));
    meterRow->addWidget(testMeter);
    form->addRow(testButton, meterField);
    connect(testButton, &QPushButton::toggled, this, &VoicePage::setTesting);
    connect(testBackend.get(), &Core::Audio::IAudioBackend::audioCaptured, this, &VoicePage::onTestCaptured);

#ifdef ACHERON_HAVE_RNNOISE
    auto *noiseSuppression = new QCheckBox(tr("Noise suppression"), this);
    noiseSuppression->setChecked(settings.noiseSuppression);
    form->addRow(noiseSuppression);
    connect(noiseSuppression, &QCheckBox::toggled, this, [this](bool enabled) {
        settings.noiseSuppression = enabled;
        settings.saveAndApply();
    });

    auto *automaticGainControl = new QCheckBox(tr("Automatic gain control"), this);
    automaticGainControl->setToolTip(tr("Evens out how loud you sound to others, like the official client does by default"));
    automaticGainControl->setChecked(settings.automaticGainControl);
    form->addRow(automaticGainControl);
    connect(automaticGainControl, &QCheckBox::toggled, this, [this](bool enabled) {
        settings.automaticGainControl = enabled;
        settings.saveAndApply();
    });
#endif

    addHotkeySettings(form);
    updatePushToTalkRows();
    auto *joinLeaveSounds = new QCheckBox(tr("Play join and leave sounds"), this);
    joinLeaveSounds->setChecked(settings.joinLeaveSounds);
    form->addRow(joinLeaveSounds);

    auto *sounds = new QWidget(this);
    QFormLayout *soundsForm = newForm();
    sounds->setLayout(soundsForm);
    for (Sound sound : Core::Audio::ALL_SOUNDS)
        addSoundRow(soundsForm, sounds, sound);
    auto *openSounds = new QPushButton(tr("Open sounds folder"), sounds);
    openSounds->setToolTip(tr("A .wav, .mp3 or .flac named user_join, user_leave or disconnect here plays instead of the built-in one"));
    auto *openSoundsRow = new QHBoxLayout();
    openSoundsRow->addWidget(openSounds);
    openSoundsRow->addStretch(1);
    soundsForm->addRow(openSoundsRow);
    connect(openSounds, &QPushButton::clicked, this, [] {
        const QString folder = Core::Audio::customSoundsFolder();
        QDir().mkpath(folder);
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    sounds->setEnabled(settings.joinLeaveSounds);
    form->addRow(sounds);
    connect(joinLeaveSounds, &QCheckBox::toggled, this, [this, sounds](bool enabled) {
        settings.joinLeaveSounds = enabled;
        sounds->setEnabled(enabled);
        settings.saveAndApply();
    });

    auto *advanced = new QWidget(this);
    QFormLayout *advancedForm = newForm();
    advanced->setLayout(advancedForm);

#ifdef ACHERON_HAVE_RNNOISE
    auto *rnnoiseVad = new QCheckBox(tr("Detect speech with RNNoise"), advanced);
    rnnoiseVad->setChecked(settings.rnnoiseVad);
    advancedForm->addRow(rnnoiseVad);
    connect(rnnoiseVad, &QCheckBox::toggled, this, [this](bool enabled) {
        settings.rnnoiseVad = enabled;
        settings.saveAndApply();
    });
#endif

    auto *application = new QComboBox(advanced);
    application->addItem(tr("VoIP"), OPUS_APPLICATION_VOIP);
    application->addItem(tr("Audio"), OPUS_APPLICATION_AUDIO);
    application->setCurrentIndex(qMax(0, application->findData(settings.opusApplication)));
    advancedForm->addRow(tr("Opus application"), application);
    connect(application, qOverload<int>(&QComboBox::activated), this, [this, application](int index) {
        settings.opusApplication = application->itemData(index).toInt();
        settings.saveAndApply();
    });

    QSlider *bitrate = addSlider(advancedForm, advanced, tr("Bitrate"), MIN_OPUS_BITRATE_KBPS, MAX_OPUS_BITRATE_KBPS, settings.opusBitrateKbps, [](int kbps) { return tr("%1 kbps").arg(kbps); });
    connect(bitrate, &QSlider::valueChanged, this, [this](int kbps) {
        settings.opusBitrateKbps = kbps;
        settings.saveAndApply();
    });
    QSlider *complexity = addSlider(advancedForm, advanced, tr("Complexity"), 0, MAX_OPUS_COMPLEXITY, settings.opusComplexity, plainNumber);
    connect(complexity, &QSlider::valueChanged, this, [this](int value) {
        settings.opusComplexity = value;
        settings.saveAndApply();
    });

    auto *signal = new QComboBox(advanced);
    signal->addItem(tr("Automatic"), OPUS_AUTO);
    signal->addItem(tr("Voice"), OPUS_SIGNAL_VOICE);
    signal->addItem(tr("Music"), OPUS_SIGNAL_MUSIC);
    signal->setCurrentIndex(qMax(0, signal->findData(settings.opusSignalType)));
    advancedForm->addRow(tr("Signal"), signal);
    connect(signal, qOverload<int>(&QComboBox::activated), this, [this, signal](int index) {
        settings.opusSignalType = signal->itemData(index).toInt();
        settings.saveAndApply();
    });

    auto *fec = new QCheckBox(tr("Forward error correction"), advanced);
    fec->setChecked(settings.opusFec);
    advancedForm->addRow(fec);
    connect(fec, &QCheckBox::toggled, this, [this](bool enabled) {
        settings.opusFec = enabled;
        settings.saveAndApply();
    });
    QSlider *packetLoss = addSlider(advancedForm, advanced, tr("Expected packet loss"), 0, MAX_PACKET_LOSS_PERCENT, settings.opusPacketLossPercent, percentText);
    connect(packetLoss, &QSlider::valueChanged, this, [this](int percent) {
        settings.opusPacketLossPercent = percent;
        settings.saveAndApply();
    });

    layout->addWidget(makeAdvancedToggle(advanced, this));
    layout->addWidget(advanced);
    layout->addWidget(restartNote(this));
    layout->addStretch(1);
}

VoicePage::~VoicePage() = default;

void VoicePage::addHotkeySettings(QFormLayout *form)
{
    auto *title = new QLabel(tr("Hotkeys"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    title->setContentsMargins(0, 8, 0, 0);
    form->addRow(title);

    auto addHotkey = [this, form](const QString &label, QString VoiceSettings::*field) {
        auto *row = new QWidget(this);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        const bool isTalkKey = field == &VoiceSettings::pushToTalkHotkey;
        QKeySequenceEdit *edit;
        if (isTalkKey) {
            auto *talkEdit = new TalkKeyEdit(TalkKey::fromString(settings.*field), row);
            talkEdit->onButton = [this, field](const TalkKey &pressed) {
                settings.*field = pressed.toString();
                updatePushToTalkRows();
                settings.saveAndApply();
            };
            edit = talkEdit;
        } else {
            edit = new QKeySequenceEdit(QKeySequence::fromString(settings.*field, QKeySequence::PortableText), row);
        }
        auto *clear = new QPushButton(tr("Clear"), row);
        rowLayout->addWidget(edit, 1);
        rowLayout->addWidget(clear);
        form->addRow(label, row);
        if (isTalkKey)
            pushToTalkRows.append(row);

        connect(edit, &QKeySequenceEdit::editingFinished, this, [this, edit, field] {
            QKeySequence chosen = edit->keySequence();
            if (chosen.isEmpty())
                return; // Clear does that, and a mouse button isn't in the sequence
            if (chosen.count() > 1) { // one key with its modifiers, not a chord
                chosen = QKeySequence(chosen[0]);
                edit->setKeySequence(chosen);
            }
            settings.*field = chosen.toString(QKeySequence::PortableText);
            updatePushToTalkRows();
            settings.saveAndApply();
        });
        connect(clear, &QPushButton::clicked, this, [this, edit, field] {
            edit->clear();
            (settings.*field).clear();
            updatePushToTalkRows();
            settings.saveAndApply();
        });
    };
    addHotkey(tr("Toggle mute"), &VoiceSettings::muteHotkey);
    addHotkey(tr("Toggle deafen"), &VoiceSettings::deafenHotkey);
    addHotkey(tr("Push to talk"), &VoiceSettings::pushToTalkHotkey);
    noTalkKeyNote = new QLabel(tr("Choose a push to talk key, or nobody will hear you."), this);
    noTalkKeyNote->setWordWrap(true);
    form->addRow(noTalkKeyNote);
    QSlider *release = addSlider(form, this, tr("Release delay"), 0, VoiceSettings::MAX_PUSH_TO_TALK_RELEASE_MS, settings.pushToTalkReleaseMs,
                                 [](int ms) { return tr("%1 ms").arg(ms); });
    release->setToolTip(tr("How long to keep sending after the push to talk key is let go"));
    pushToTalkRows.append(release->parentWidget());
    connect(release, &QSlider::valueChanged, this, [this](int ms) {
        settings.pushToTalkReleaseMs = ms;
        settings.saveAndApply();
    });

    auto *global = new QCheckBox(tr("Work while Acheron isn't focused (during calls)"), this);
    global->setChecked(settings.globalHotkeys);
    QString keyRule = tr("Keys need Ctrl, Alt or the Windows/Command key unless they're F-keys, so typing elsewhere isn't affected.");
    if (GlobalHotkeys::talkKeyCanBeAny())
        keyRule += QLatin1Char(' ') + tr("Push to talk can be any key or a spare mouse button, other programs still get it.");
    else
        keyRule += QLatin1Char(' ') + tr("A mouse button for push to talk only works in Acheron's own window.");
    global->setToolTip(keyRule);
    form->addRow(global);
    connect(global, &QCheckBox::toggled, this, [this](bool enabled) {
        settings.globalHotkeys = enabled;
        settings.saveAndApply();
    });
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        auto *note = new QLabel(tr("On Wayland your desktop may ask you to confirm these keys, and has the final say on them."), this);
        note->setWordWrap(true);
        form->addRow(note);
    }
}

void VoicePage::updatePushToTalkRows()
{
    sensitivity->setEnabled(!settings.pushToTalk);
    for (QWidget *row : std::as_const(pushToTalkRows))
        row->setEnabled(settings.pushToTalk);
    noTalkKeyNote->setVisible(settings.pushToTalk && settings.pushToTalkHotkey.isEmpty());
}

void VoicePage::addSoundRow(QFormLayout *form, QWidget *parent, Sound sound)
{
    auto *field = new QWidget(parent);
    auto *row = new QHBoxLayout(field);
    row->setContentsMargins(0, 0, 0, 0);
    auto *file = new QLabel(field);
    row->addWidget(file, 1);
    auto *play = new QPushButton(tr("Play"), field);
    row->addWidget(play);
    auto *change = new QPushButton(tr("Change…"), field);
    row->addWidget(change);
    auto *reset = new QPushButton(tr("Reset"), field);
    row->addWidget(reset);
    form->addRow(soundTitle(sound), field);

    auto refresh = [sound, file, reset] {
        const QString custom = Core::Audio::customSoundFile(sound);
        file->setText(custom.isEmpty() ? tr("Built-in") : QFileInfo(custom).fileName());
        file->setToolTip(QDir::toNativeSeparators(custom));
        reset->setEnabled(!custom.isEmpty());
    };
    refresh();
    soundRowRefreshers.push_back(refresh);

    connect(play, &QPushButton::clicked, this, [this, sound] { playSound(sound); });
    connect(reset, &QPushButton::clicked, this, [sound, refresh] {
        Core::Audio::resetCustomSound(sound);
        refresh();
    });
    connect(change, &QPushButton::clicked, this, [this, sound, file, refresh] {
        auto *dialog = new QFileDialog(this, tr("Choose a sound"), QString(), tr("Sounds (*.wav *.mp3 *.flac)"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setFileMode(QFileDialog::ExistingFile);
        connect(dialog, &QFileDialog::fileSelected, this, [sound, file, refresh](const QString &path) {
            const std::optional<Core::Audio::SoundFileProblem> problem = Core::Audio::setCustomSound(sound, path);
            refresh();
            if (problem)
                file->setText(problemText(*problem));
        });
        dialog->open();
    });
}

void VoicePage::playSound(Sound sound)
{
    Core::Audio::playSoundOn(*testBackend, Core::Audio::loadSound(sound), settings.outputDevice, settings.outputVolume);
}

void VoicePage::showEvent(QShowEvent *event)
{
    for (const std::function<void()> &refresh : soundRowRefreshers)
        refresh();
    QWidget::showEvent(event);
}

void VoicePage::hideEvent(QHideEvent *event)
{
    testButton->setChecked(false);
    QWidget::hideEvent(event);
}

void VoicePage::fillDevices()
{
    fillDeviceCombo(inputDevice, testBackend->availableInputDevices(), settings.inputDevice);
    fillDeviceCombo(outputDevice, testBackend->availableOutputDevices(), settings.outputDevice);
}

void VoicePage::setTesting(bool testing)
{
    testButton->setText(testing ? tr("Stop") : tr("Test"));
    if (!testing) {
        testBackend->stopCapture();
        testMeter->setLevel(0.0f);
        return;
    }
    testBackend->setInputDevice(settings.inputDevice);
    testBackend->setInputGain(settings.inputGain);
    testBackend->startCapture();
}

void VoicePage::onTestCaptured(const QByteArray &pcm)
{
    testMeter->setLevel(Core::Audio::rmsOf(reinterpret_cast<const int16_t *>(pcm.constData()), static_cast<int>(pcm.size() / static_cast<int>(sizeof(int16_t)))));
}

} // namespace UI
} // namespace Acheron
