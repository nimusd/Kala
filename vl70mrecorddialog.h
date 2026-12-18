#ifndef VL70MRECORDDIALOG_H
#define VL70MRECORDDIALOG_H

#include <QDialog>
#include <QVector>
#include <QString>
#include <QStringList>
#include "midiinput.h"
#include "vl70mtuning.h"
#include "vl70mtakeconverter.h"

class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;
class QCheckBox;
class QPushButton;
class QTimer;
class ScoreCanvasWindow;
class Track;
class Container;
class AudioEngine;
class SounitGraph;

/**
 * Record VL70-m MIDI: captures the module's MIDI output while the transport
 * plays and adds the take to a track as notes.
 *
 * What is captured: note on/off, velocity, pitch bend, and every control
 * change that matches an active CC row of the VL70-m container that opened
 * the dialog. Breath CC2 drives the note's dynamics (the WX5 controls
 * amplitude with breath); the volume row's CC7 is the fallback. Pitch is
 * snapped to the project scale active at each note's start; the recorded
 * bend is kept as a pitch curve rebased onto the snapped pitch, so
 * glides/vibrato survive. The take is one undoable step.
 *
 * The module is monophonic: a new note-on closes the previous note at that
 * instant. The module's own SCALE TUNING is not present in its MIDI stream,
 * which is why the conversion snaps to the project scale.
 */
class Vl70mRecordDialog : public QDialog
{
    Q_OBJECT

public:
    Vl70mRecordDialog(ScoreCanvasWindow *scoreWindow, Track *targetTrack,
                      int targetTrackIndex, Container *vl70mContainer,
                      QWidget *parent = nullptr);
    ~Vl70mRecordDialog() override;

protected:
    // Any close path finishes the take first (like the bake pass).
    void done(int result) override;

private slots:
    void onStartClicked();
    void onStopClicked();
    void onPlaybackStarted();
    void onPlaybackStopped();
    void refreshInputPorts();
    void onMonitorToggled(bool checked);
    void onMonitorSourceChanged();
    void onDeviceChanged();

private:
    void finalizeTake();
    void restoreTargetState();
    void setRecordingUi(bool recording);
    void updatePitchNote();

    // Live monitor (hear incoming MIDI through Kala's sine / a sounit)
    bool startMonitor();
    void stopMonitor();
    void applyMonitorSource(AudioEngine *engine);
    void updateLivePitchTable(bool force = false);
    void updateMonitorNote();
    SounitGraph *monitorGraphTemplate(AudioEngine *engine);
    int monitorVariation() const;

    ScoreCanvasWindow *m_scoreWindow = nullptr;
    Track *m_targetTrack = nullptr;
    int m_targetTrackIndex = -1;
    QVector<Vl70mTakeConverter::CcRow> m_ccRows;

    QComboBox *m_inputCombo = nullptr;
    QSpinBox *m_bendSpin = nullptr;
    QComboBox *m_pitchCombo = nullptr;
    QLabel *m_pitchNote = nullptr;
    QVector<Vl70mTuning::Entry> m_tuningEntries;
    QLabel *m_targetLabel = nullptr;
    QLabel *m_status = nullptr;
    QCheckBox *m_muteBox = nullptr;
    QCheckBox *m_monitorBox = nullptr;
    QComboBox *m_monitorSourceCombo = nullptr;
    QDoubleSpinBox *m_breathSensSpin = nullptr;
    QLabel *m_monitorNote = nullptr;
    QTimer *m_liveTimer = nullptr;
    QString m_liveScaleKey;
    bool m_monitorGraphUsable = false;
    QPushButton *m_startBtn = nullptr;
    QPushButton *m_stopBtn = nullptr;

    MidiInputRecorder m_recorder;
    bool m_recording = false;
    qint64 m_t0Ns = -1;
    double m_transportStartMs = 0.0;
    bool m_muteChanged = false;
    bool m_wasMuted = false;
};

#endif // VL70MRECORDDIALOG_H
