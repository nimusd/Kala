#include "vl70mrecorddialog.h"
#include "scorecanvaswindow.h"
#include "scorecanvas.h"
#include "scorecanvascommands.h"
#include "timeline.h"
#include "track.h"
#include "container.h"
#include "vl70mrows.h"
#include "scale.h"
#include "audioengine.h"
#include "sounitgraph.h"
#include <QComboBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QCheckBox>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSettings>
#include <QSet>
#include <QTimer>
#include <QSignalBlocker>
#include <QDebug>
#include <cmath>

namespace {

// Same nearest-line snap as ScoreCanvas::snapToNearestScaleLineAtTime, without
// its per-call debug logging (the live pitch table rebuilds 128 entries).
double snapToScaleQuiet(const Scale &scale, double base, double hz)
{
    const int degreeCount = scale.getDegreeCount();
    double closest = hz;
    double minDistance = 0.0;
    bool found = false;
    for (int octave = 0; octave <= 9; ++octave) {
        const double octaveBase = base * std::pow(2.0, octave);
        for (int degree = 0; degree < degreeCount; ++degree) {
            const double freq = octaveBase * scale.getRatio(degree);
            if (freq < 20.0 || freq > 8000.0)
                continue;
            const double distance = std::abs(hz - freq);
            if (!found || distance < minDistance) {
                minDistance = distance;
                closest = freq;
                found = true;
            }
        }
    }
    return closest;
}

} // namespace

Vl70mRecordDialog::Vl70mRecordDialog(ScoreCanvasWindow *scoreWindow,
                                     Track *targetTrack, int targetTrackIndex,
                                     Container *vl70mContainer, QWidget *parent)
    : QDialog(parent)
    , m_scoreWindow(scoreWindow)
    , m_targetTrack(targetTrack)
    , m_targetTrackIndex(targetTrackIndex)
{
    setWindowTitle("Record VL70-m MIDI");
    resize(640, 440);

    // Snapshot the container's active CC rows. The take is converted by row
    // name, so later inspector edits cannot change an in-flight recording.
    if (vl70mContainer) {
        QSet<int> usedCc;
        for (const Vl70mRows::Row &row : Vl70mRows::catalog()) {
            if (row.kind == Vl70mRows::Kind::Nrpn) continue;
            if (!Vl70mRows::isActive(vl70mContainer, row)) continue;
            const int cc = Vl70mRows::ccNum(vl70mContainer, row);
            if (usedCc.contains(cc)) continue;
            usedCc.insert(cc);
            Vl70mTakeConverter::CcRow entry;
            entry.cc = cc;
            entry.name = row.name;
            entry.isVolume = (row.kind == Vl70mRows::Kind::Volume);
            m_ccRows.append(entry);
        }
    }

    QLabel *intro = new QLabel(
        "Play the module while the composition runs. Note on/off, pitch bend, "
        "and every controller matching an active CC row are captured from the "
        "module's MIDI output and added to the target track as one undoable "
        "take. Breath (CC2) becomes the note's dynamics — the WX5's amplitude "
        "source — while the breath row still gets its CC2 curve for playback. "
        "Pitch follows the Pitch mapping below — white-key degrees by default "
        "(C=1, D=2, …), with the project scale supplying the exact pitches. "
        "For a clean take, freeze or bake the other VL70-m tracks first — live "
        "MIDI from them can echo into the recording.");
    intro->setWordWrap(true);

    m_inputCombo = new QComboBox();
    m_inputCombo->setMinimumWidth(280);
    QPushButton *inputRefreshBtn = new QPushButton("Refresh");
    inputRefreshBtn->setFixedWidth(80);
    QWidget *inputRow = new QWidget();
    QHBoxLayout *inputRowLayout = new QHBoxLayout(inputRow);
    inputRowLayout->setContentsMargins(0, 0, 0, 0);
    inputRowLayout->setSpacing(6);
    inputRowLayout->addWidget(m_inputCombo, 1);
    inputRowLayout->addWidget(inputRefreshBtn);

    m_bendSpin = new QSpinBox();
    m_bendSpin->setRange(0, 24);
    m_bendSpin->setSuffix(" semitones");
    {
        const double containerRange = vl70mContainer
            ? vl70mContainer->getParameter("pitchBendRange", 2.0) : 2.0;
        QSettings settings;
        const int saved = settings.value("vl70m/recordBendRange",
                                         qRound(containerRange)).toInt();
        m_bendSpin->setValue(qBound(0, saved, 24));
    }

    // Pitch mapping. The default is the WX5 "C version" rule: the played note
    // name is the scale degree (C -> 1, D -> 2, ...), and the project scale
    // supplies the exact pitch. The module-tuning key map (for playing the
    // third-dropdown black-key maps) and a plain project-scale snap are also
    // available.
    m_tuningEntries = Vl70mTuning::buildEntries();
    m_pitchCombo = new QComboBox();
    m_pitchCombo->addItem("White-key degrees (C=1, D=2, …)", -2);
    m_pitchCombo->addItem("Project scale (snap to Kala)", -1);
    for (int i = 0; i < m_tuningEntries.size(); ++i)
        m_pitchCombo->addItem(m_tuningEntries[i].name, i);
    m_pitchCombo->setCurrentIndex(0);  // white-key degrees

    m_pitchNote = new QLabel();
    m_pitchNote->setStyleSheet("color: gray; font-size: 10px;");
    m_pitchNote->setWordWrap(true);

    m_targetLabel = new QLabel();
    m_targetLabel->setWordWrap(true);

    // Live monitor: hear the incoming MIDI through Kala instead of (or
    // beside) the module — a pure sine for checking the recorded pitch, or
    // the target track's own audio sounit.
    m_monitorBox = new QCheckBox("Hear live through Kala while you play");
    m_monitorBox->setToolTip(
        "Monitors the selected MIDI input in real time through Kala's audio "
        "path using the same pitch mapping as the take. Works before and "
        "during a recording.");
    m_monitorSourceCombo = new QComboBox();
    m_monitorSourceCombo->addItem("Pure sine (pitch reference)", 0);
    {
        AudioEngine *engine = scoreWindow ? scoreWindow->getAudioEngine() : nullptr;
        m_monitorGraphUsable = (monitorGraphTemplate(engine) != nullptr);
        if (m_monitorGraphUsable) {
            m_monitorSourceCombo->addItem(
                QString("Target track sounit (variation %1)").arg(monitorVariation()), 1);
        }
    }
    m_monitorNote = new QLabel();
    m_monitorNote->setWordWrap(true);

    // Breath-to-volume sensitivity for the live monitor: volume scales as
    // breath^(1/sensitivity). 0.5 = squared, 1.0 = linear, 2.0 = sqrt.
    m_breathSensSpin = new QDoubleSpinBox();
    m_breathSensSpin->setRange(0.25, 4.0);
    m_breathSensSpin->setSingleStep(0.05);
    m_breathSensSpin->setDecimals(2);
    m_breathSensSpin->setToolTip(
        "How strongly breath drives the monitor's volume: volume scales as "
        "breath^(1/sensitivity). 0.5 = squared, 1.0 = linear, 2.0 = square "
        "root, 4.0 = fourth root. Lower = needs more breath; higher = softer "
        "breath becomes audible sooner (full-breath level stays the same).");
    {
        QSettings settings;
        const QString key = "vl70m/monitorBreathSensitivity";
        double value = settings.value(key, 1.0).toDouble();
        if (!settings.value("vl70m/monitorBreathSensitivityV2", false).toBool()) {
            // Scale recalibrated: the old 0.25 (squared) is now 0.5, leaving
            // room below for an even gentler response. Double saved values once.
            if (settings.contains(key))
                value = qBound(0.25, value * 2.0, 4.0);
            settings.setValue(key, value);
            settings.setValue("vl70m/monitorBreathSensitivityV2", true);
        }
        m_breathSensSpin->setValue(qBound(0.25, value, 4.0));
    }

    m_muteBox = new QCheckBox(
        "Mute the target track during the take (keeps its notes off the "
        "monophonic module)");
    m_muteBox->setChecked(true);

    m_status = new QLabel();
    m_status->setWordWrap(true);

    QLabel *loopWarning = new QLabel();
    loopWarning->setStyleSheet("color: #b00020; font-size: 10px;");
    loopWarning->setWordWrap(true);
    const bool loopActive = scoreWindow && scoreWindow->getTimeline()
        && scoreWindow->getTimeline()->hasLoop();
    loopWarning->setText(loopActive
        ? "The timeline loop is active. Turn the loop off before recording — "
          "a looping transport cannot be captured as one take."
        : QString());
    loopWarning->setVisible(loopActive);

    m_startBtn = new QPushButton("Start recording");
    m_stopBtn = new QPushButton("Stop");
    m_stopBtn->setEnabled(false);
    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QFormLayout *form = new QFormLayout();
    form->addRow("Input device:", inputRow);
    form->addRow("Bend range:", m_bendSpin);
    form->addRow("Pitch mapping:", m_pitchCombo);
    form->addRow("", m_pitchNote);
    form->addRow("Target:", m_targetLabel);
    form->addRow("Live monitor:", m_monitorBox);
    form->addRow("Monitor voice:", m_monitorSourceCombo);
    form->addRow("Breath sensitivity:", m_breathSensSpin);
    form->addRow("", m_monitorNote);

    QHBoxLayout *takeRow = new QHBoxLayout();
    takeRow->addWidget(m_startBtn);
    takeRow->addWidget(m_stopBtn);
    takeRow->addStretch();
    takeRow->addWidget(buttons);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(intro);
    mainLayout->addLayout(form);
    mainLayout->addWidget(m_muteBox);
    mainLayout->addWidget(loopWarning);
    mainLayout->addWidget(m_status);
    mainLayout->addStretch();
    mainLayout->addLayout(takeRow);

    connect(inputRefreshBtn, &QPushButton::clicked,
            this, &Vl70mRecordDialog::refreshInputPorts);
    connect(m_startBtn, &QPushButton::clicked,
            this, &Vl70mRecordDialog::onStartClicked);
    connect(m_stopBtn, &QPushButton::clicked,
            this, &Vl70mRecordDialog::onStopClicked);

    if (scoreWindow) {
        connect(scoreWindow, &ScoreCanvasWindow::playbackStarted,
                this, &Vl70mRecordDialog::onPlaybackStarted);
        connect(scoreWindow, &ScoreCanvasWindow::playbackStopped,
                this, &Vl70mRecordDialog::onPlaybackStopped);
    }
    connect(m_pitchCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this]() {
                updatePitchNote();
                updateLivePitchTable(true);
            });
    connect(m_monitorBox, &QCheckBox::toggled,
            this, &Vl70mRecordDialog::onMonitorToggled);
    connect(m_monitorSourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { onMonitorSourceChanged(); });
    connect(m_inputCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { onDeviceChanged(); });
    connect(m_bendSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int value) {
                if (AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr)
                    engine->setLiveMonitorBendRange(value);
            });
    connect(m_breathSensSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, [this](double value) {
                QSettings().setValue("vl70m/monitorBreathSensitivity", value);
                if (AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr)
                    engine->setLiveMonitorBreathSensitivity(value);
            });

    // Live MIDI sink: the RtMidi callback hands every message straight to the
    // audio engine's lock-free ring (no UI-thread hop), so monitor latency is
    // just the audio buffer. Capturing starts only when a take starts.
    if (AudioEngine *engine = scoreWindow ? scoreWindow->getAudioEngine() : nullptr) {
        engine->setLiveMonitorBreathSensitivity(m_breathSensSpin->value());
        m_recorder.setEventSink([engine](const MidiInputEvent &ev) {
            engine->pushLiveMidiEvent(ev.status, ev.data1, ev.data2);
        });
    }
    m_recorder.setCapturing(false);

    m_liveTimer = new QTimer(this);
    m_liveTimer->setInterval(40);
    connect(m_liveTimer, &QTimer::timeout,
            this, [this]() { updateLivePitchTable(false); });

    refreshInputPorts();

    // Target description.
    QString trackName = m_targetTrack ? m_targetTrack->getName()
                                      : QString("(track %1)").arg(m_targetTrackIndex);
    int existing = 0;
    int variation = 0;
    if (ScoreCanvas *canvas = scoreWindow ? scoreWindow->getScoreCanvas() : nullptr) {
        variation = canvas->getActiveVariationForNewNotes();
        for (const Note &note : canvas->getPhrase().getNotes())
            if (note.getTrackIndex() == m_targetTrackIndex) ++existing;
    }
    m_targetLabel->setText(QString("%1 — variation %2 — %3 existing note%4")
                               .arg(trackName)
                               .arg(variation)
                               .arg(existing)
                               .arg(existing == 1 ? "" : "s"));

    if (!m_targetTrack) {
        m_startBtn->setEnabled(false);
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("No target track — open the container from a track's sounit.");
    } else if (loopActive) {
        m_status->setText("Turn the loop off to enable recording.");
    } else {
        m_status->setText("Ready.");
    }

    updatePitchNote();
    updateMonitorNote();
}

void Vl70mRecordDialog::updatePitchNote()
{
    ScoreCanvas *canvas = m_scoreWindow ? m_scoreWindow->getScoreCanvas() : nullptr;
    if (!canvas) {
        m_pitchNote->clear();
        return;
    }
    const Scale projectScale =
        canvas->getScaleAtTime(m_scoreWindow->getPlaybackStartPosition());
    const int data = m_pitchCombo->currentData().toInt();
    if (data == -2) {
        m_pitchNote->setText(
            QString("C D E F G A B → degrees 1–%1 of the project scale (%2); "
                    "black keys snap to the nearest scale degree.")
                .arg(projectScale.getDegreeCount())
                .arg(projectScale.getName()));
        return;
    }
    if (data < 0 || data >= m_tuningEntries.size()) {
        m_pitchNote->setText(QString("Snaps each key to the project scale (%1).")
                                 .arg(projectScale.getName()));
        return;
    }
    const Vl70mTuning::Entry &entry = m_tuningEntries[data];
    QString text = QString("Uses the module tuning's key map — %1.").arg(entry.name);
    if (entry.scaleId != projectScale.getScaleId()) {
        text += QString(" Project scale is %1; set it to %2 for matching degree lines.")
                    .arg(projectScale.getName(), entry.name);
    }
    m_pitchNote->setText(text);
}

Vl70mRecordDialog::~Vl70mRecordDialog()
{
    stopMonitor();
    m_recorder.setCapturing(false);
    m_recorder.close();
    if (m_recording) {
        restoreTargetState();
    }
}

void Vl70mRecordDialog::refreshInputPorts()
{
    const QString current = m_inputCombo->currentData().toBool()
        ? m_inputCombo->currentText() : QString();
    m_inputCombo->clear();

    const QStringList ports = MidiInput::availablePorts();
    if (ports.isEmpty()) {
        m_inputCombo->addItem("No MIDI input devices found", false);
        return;
    }
    for (const QString &port : ports)
        m_inputCombo->addItem(port, true);

    QString wanted = current;
    if (wanted.isEmpty())
        wanted = MidiInput::configuredDevice();
    int index = m_inputCombo->findText(wanted);
    if (index < 0)
        index = 0;
    m_inputCombo->setCurrentIndex(index);
}

void Vl70mRecordDialog::onStartClicked()
{
    if (m_recording || !m_scoreWindow)
        return;

    ScoreCanvas *canvas = m_scoreWindow->getScoreCanvas();
    if (!canvas || !m_targetTrack) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("No target track available.");
        return;
    }
    if (m_scoreWindow->getTimeline() && m_scoreWindow->getTimeline()->hasLoop()) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("Turn the timeline loop off before recording.");
        return;
    }
    if (!m_inputCombo->currentData().toBool()) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("Select a MIDI input device (Refresh after plugging one in).");
        return;
    }

    const QString device = m_inputCombo->currentText();
    if (!m_recorder.isOpen() || m_recorder.deviceName() != device) {
        QString error;
        if (!m_recorder.open(device, &error)) {
            m_status->setStyleSheet("color: #b00020;");
            m_status->setText(error);
            return;
        }
    }
    MidiInput::setConfiguredDevice(device);
    m_recorder.takeEvents();          // discard anything captured before the take
    m_recorder.setCapturing(true);
    QSettings().setValue("vl70m/recordBendRange", m_bendSpin->value());

    // Start from a clean transport. This may emit playbackStopped, but the
    // take has not started yet (m_recording is still false).
    m_scoreWindow->stopPlayback();

    m_transportStartMs = m_scoreWindow->getPlaybackStartPosition();
    m_t0Ns = -1;
    m_recording = true;

    m_muteChanged = false;
    if (m_targetTrack && m_muteBox->isChecked() && !m_targetTrack->isMuted()) {
        m_wasMuted = false;
        m_targetTrack->setMuted(true);
        m_muteChanged = true;
    }

    setRecordingUi(true);
    m_status->setStyleSheet("");
    m_status->setText("Recording — play the module. Stop to finish the take.");

    // The transport may have no notes (first take); play() then returns without
    // starting, and the take clock starts here instead.
    m_scoreWindow->play();
    if (m_t0Ns < 0)
        m_t0Ns = m_recorder.elapsedNs();
}

void Vl70mRecordDialog::onStopClicked()
{
    if (!m_recording)
        return;
    if (m_scoreWindow)
        m_scoreWindow->stopPlayback();  // emits playbackStopped when playing
    if (m_recording)
        finalizeTake();                 // no transport was running
}

void Vl70mRecordDialog::onPlaybackStarted()
{
    if (m_recording && m_t0Ns < 0)
        m_t0Ns = m_recorder.elapsedNs();
}

void Vl70mRecordDialog::onPlaybackStopped()
{
    if (m_recording)
        finalizeTake();
}

void Vl70mRecordDialog::finalizeTake()
{
    if (!m_recording)
        return;
    m_recording = false;

    const qint64 stopNs = m_recorder.elapsedNs();
    m_recorder.setCapturing(false);
    const QVector<MidiInputEvent> events = m_recorder.takeEvents();
    // Keep the port open if live monitoring continues; otherwise close it.
    if (!m_monitorBox || !m_monitorBox->isChecked())
        m_recorder.close();

    restoreTargetState();
    setRecordingUi(false);

    ScoreCanvas *canvas = m_scoreWindow ? m_scoreWindow->getScoreCanvas() : nullptr;
    if (!canvas) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("The score canvas is no longer available.");
        return;
    }
    if (events.isEmpty() || m_t0Ns < 0) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("No MIDI was captured — check the input device and "
                          "that the module transmits the performance on MIDI OUT.");
        return;
    }

    const double stopMs = static_cast<double>(stopNs - m_t0Ns) / 1e6;
    const int mappingData = m_pitchCombo->currentData().toInt();
    const bool whiteKeyMode = (mappingData == -2);
    const Vl70mTuning::Entry *tuningEntry =
        (mappingData >= 0 && mappingData < m_tuningEntries.size())
            ? &m_tuningEntries[mappingData] : nullptr;
    const auto mapPitch = [canvas, tuningEntry, whiteKeyMode]
                          (int midiNote, double keyHz, double atMs) {
        if (tuningEntry)
            return Vl70mTuning::tunedPitchHz(midiNote, *tuningEntry);
        if (whiteKeyMode) {
            const Scale scale = canvas->getScaleAtTime(atMs);
            const double base = canvas->getBaseFrequencyAtTime(atMs);
            const double hz = Vl70mTuning::whiteKeyDegreePitchHz(midiNote, scale, base);
            if (hz > 0.0)
                return hz;
        }
        return canvas->snapToNearestScaleLineAtTime(keyHz, atMs);
    };

    QStringList capturedRows;
    const int variation = canvas->getActiveVariationForNewNotes();
    QVector<Note> notes = Vl70mTakeConverter::buildNotes(
        events, m_t0Ns, m_transportStartMs, stopMs, m_bendSpin->value(),
        m_ccRows, mapPitch, m_targetTrackIndex, variation, &capturedRows);

    if (notes.isEmpty()) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText(QString("Captured %1 MIDI event(s) but no notes.")
                              .arg(events.size()));
        return;
    }

    canvas->getUndoStack()->push(
        new AddNotesCommand(&canvas->getPhrase(), notes, canvas));

    QString summary = QString("Recorded %1 note%2.")
                          .arg(notes.size())
                          .arg(notes.size() == 1 ? "" : "s");
    if (!capturedRows.isEmpty())
        summary += " Curves: " + capturedRows.join(", ") + ".";
    summary += tuningEntry
        ? QString(" Pitch: %1.").arg(tuningEntry->name)
        : (whiteKeyMode ? QStringLiteral(" Pitch: white-key degrees.")
                        : QStringLiteral(" Pitch: project scale."));
    summary += " The take is one undo step.";
    m_status->setStyleSheet("");
    m_status->setText(summary);
    qDebug() << "Vl70mRecordDialog:" << summary;
}

void Vl70mRecordDialog::setRecordingUi(bool recording)
{
    m_startBtn->setEnabled(!recording && m_targetTrack != nullptr);
    m_stopBtn->setEnabled(recording);
    m_inputCombo->setEnabled(!recording);
    m_bendSpin->setEnabled(!recording);
    m_pitchCombo->setEnabled(!recording);
    m_muteBox->setEnabled(!recording);
    m_monitorSourceCombo->setEnabled(!recording);
}

void Vl70mRecordDialog::restoreTargetState()
{
    if (m_targetTrack && m_muteChanged)
        m_targetTrack->setMuted(m_wasMuted);
    m_muteChanged = false;
}

void Vl70mRecordDialog::done(int result)
{
    if (m_recording) {
        if (m_scoreWindow)
            m_scoreWindow->stopPlayback();
        if (m_recording)
            finalizeTake();
    }
    stopMonitor();
    restoreTargetState();
    QDialog::done(result);
}

int Vl70mRecordDialog::monitorVariation() const
{
    ScoreCanvas *canvas = m_scoreWindow ? m_scoreWindow->getScoreCanvas() : nullptr;
    return canvas ? canvas->getActiveVariationForNewNotes() : 0;
}

SounitGraph *Vl70mRecordDialog::monitorGraphTemplate(AudioEngine *engine)
{
    if (!engine || !m_targetTrack)
        return nullptr;
    const int variation = monitorVariation();
    SounitGraph *g = m_targetTrack->getGraphForVariation(variation);
    if (g && g->isValid() && g->getSampleRate() != engine->getSampleRate()) {
        // Graphs built at another rate would play at the wrong pitch.
        m_targetTrack->rebuildAllGraphsAtRate(engine->getSampleRate());
        g = m_targetTrack->getGraphForVariation(variation);
    }
    if (!g || !g->isValid())
        return nullptr;
    return g;
}

void Vl70mRecordDialog::updateMonitorNote()
{
    if (!m_monitorNote)
        return;
    m_monitorNote->setStyleSheet("color: gray; font-size: 10px;");
    if (m_monitorBox && m_monitorBox->isChecked()) {
        const int source = m_monitorSourceCombo->currentData().toInt();
        if (source == 1) {
            m_monitorNote->setText(
                QString("Monitoring through Kala: %1 sounit (variation %2).")
                    .arg(m_targetTrack ? m_targetTrack->getName() : QStringLiteral("track"))
                    .arg(monitorVariation()));
        } else {
            m_monitorNote->setText(
                "Monitoring through Kala: pure sine (pitch follows the mapping above).");
        }
        return;
    }
    if (m_monitorGraphUsable) {
        m_monitorNote->setText(
            "Live monitor plays incoming MIDI through Kala — pure sine by "
            "default, or the target track's sounit. Pitch follows the Pitch "
            "mapping and Bend range above; breath (CC2) drives volume. Works "
            "before and during a take.");
    } else {
        m_monitorNote->setText(
            "Live monitor plays incoming MIDI through Kala's pure sine. Pitch "
            "follows the Pitch mapping and Bend range above; breath (CC2) "
            "drives volume. The target track has no audio sounit (MIDI-only or "
            "unbuilt), so only the sine is available.");
    }
}

void Vl70mRecordDialog::onMonitorToggled(bool checked)
{
    if (checked) {
        if (!startMonitor()) {
            // startMonitor reported the problem; revert the checkbox.
            {
                QSignalBlocker blocker(m_monitorBox);
                m_monitorBox->setChecked(false);
            }
            stopMonitor();
            return;
        }
    } else {
        stopMonitor();
    }
    updateMonitorNote();
}

bool Vl70mRecordDialog::startMonitor()
{
    AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr;
    if (!engine) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("No audio engine available for live monitoring.");
        return false;
    }
    if (!m_inputCombo->currentData().toBool()) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText("Select a MIDI input device for live monitoring.");
        return false;
    }
    const QString device = m_inputCombo->currentText();
    if (!m_recorder.isOpen() || m_recorder.deviceName() != device) {
        QString error;
        if (!m_recorder.open(device, &error)) {
            m_status->setStyleSheet("color: #b00020;");
            m_status->setText(error);
            return false;
        }
        MidiInput::setConfiguredDevice(device);
    }

    applyMonitorSource(engine);
    engine->setLiveMonitorBendRange(m_bendSpin->value());
    engine->setLiveMonitorBreathSensitivity(m_breathSensSpin->value());
    updateLivePitchTable(true);
    engine->setLiveMonitorActive(true);
    m_liveTimer->start();
    m_status->setStyleSheet("");
    return true;
}

void Vl70mRecordDialog::stopMonitor()
{
    if (m_liveTimer)
        m_liveTimer->stop();
    if (AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr) {
        engine->setLiveMonitorActive(false);
        engine->setLiveMonitorGraph(nullptr);
    }
    if (!m_recording)
        m_recorder.close();
    updateMonitorNote();
}

void Vl70mRecordDialog::applyMonitorSource(AudioEngine *engine)
{
    if (!engine)
        return;
    int source = m_monitorSourceCombo->currentData().toInt();
    SounitGraph *g = (source == 1) ? monitorGraphTemplate(engine) : nullptr;
    if (source == 1 && !g) {
        // Sounit unavailable (e.g. MIDI-only track): fall back to the sine.
        source = 0;
        {
            QSignalBlocker blocker(m_monitorSourceCombo);
            m_monitorSourceCombo->setCurrentIndex(0);
        }
    }
    engine->setLiveMonitorGraph(g);
    engine->setLiveMonitorSource(source);
}

void Vl70mRecordDialog::onMonitorSourceChanged()
{
    AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr;
    if (m_monitorBox && m_monitorBox->isChecked() && engine) {
        applyMonitorSource(engine);
        engine->setLiveMonitorActive(true);
    }
    updateMonitorNote();
}

void Vl70mRecordDialog::onDeviceChanged()
{
    if (!m_monitorBox || !m_monitorBox->isChecked() || m_recording)
        return;
    if (!m_inputCombo->currentData().toBool())
        return;
    const QString device = m_inputCombo->currentText();
    if (m_recorder.isOpen() && m_recorder.deviceName() == device)
        return;
    QString error;
    if (!m_recorder.open(device, &error)) {
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText(error);
        {
            QSignalBlocker blocker(m_monitorBox);
            m_monitorBox->setChecked(false);
        }
        stopMonitor();
        return;
    }
    MidiInput::setConfiguredDevice(device);
}

void Vl70mRecordDialog::updateLivePitchTable(bool force)
{
    AudioEngine *engine = m_scoreWindow ? m_scoreWindow->getAudioEngine() : nullptr;
    ScoreCanvas *canvas = m_scoreWindow ? m_scoreWindow->getScoreCanvas() : nullptr;
    if (!engine || !canvas)
        return;

    // While recording, follow the take's own clock (transportStartMs + time
    // since the take started) — the same basis buildNotes() maps notes on.
    // That keeps the monitor in step even when the transport never runs
    // (an empty score: play() returns without starting, isPlaying stays
    // false), where the transport position would sit at the start forever.
    double atMs;
    if (m_recording && m_t0Ns >= 0) {
        atMs = m_transportStartMs
               + static_cast<double>(m_recorder.elapsedNs() - m_t0Ns) / 1e6;
    } else if (m_scoreWindow->isTransportPlaying()) {
        atMs = m_scoreWindow->getPlaybackTime();
    } else {
        atMs = m_scoreWindow->getPlaybackStartPosition();
    }
    if (atMs < 0.0)
        atMs = 0.0;
    const int mappingData = m_pitchCombo->currentData().toInt();
    const Scale scale = canvas->getScaleAtTime(atMs);
    const double base = canvas->getBaseFrequencyAtTime(atMs);

    // Recompute only when the effective mapping changed (scale/key/base).
    QString key = QString("%1|%2|%3|%4|%5")
            .arg(mappingData)
            .arg(scale.getScaleId())
            .arg(scale.getDegreeCount())
            .arg(scale.getTonicIndex())
            .arg(base, 0, 'g', 17);
    for (int d = 0; d < scale.getDegreeCount(); ++d)
        key += "|" + QString::number(scale.getRatio(d), 'g', 17);
    if (!force && key == m_liveScaleKey)
        return;
    m_liveScaleKey = key;

    const bool whiteKeyMode = (mappingData == -2);
    const Vl70mTuning::Entry *entry =
        (mappingData >= 0 && mappingData < m_tuningEntries.size())
            ? &m_tuningEntries[mappingData] : nullptr;

    QVector<double> table(128);
    for (int note = 0; note < 128; ++note) {
        const double keyHz = 440.0 * std::pow(2.0, (note - 69) / 12.0);
        double hz = -1.0;
        if (entry) {
            hz = Vl70mTuning::tunedPitchHz(note, *entry);
        } else if (whiteKeyMode) {
            hz = Vl70mTuning::whiteKeyDegreePitchHz(note, scale, base);
            if (!(hz > 0.0))
                hz = snapToScaleQuiet(scale, base, keyHz);
        } else {
            hz = snapToScaleQuiet(scale, base, keyHz);
        }
        table[note] = (hz > 0.0) ? hz : keyHz;
    }
    engine->setLiveMonitorPitchTable(table);
}
