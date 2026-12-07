#ifndef VL70MTUNINGDIALOG_H
#define VL70MTUNINGDIALOG_H

#include <QDialog>
#include <QVector>
#include <QString>
#include <vector>
#include "vl70mtuning.h"

class RtMidiOut;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QTimer;

/**
 * VL70-m SCALE TUNING sender (minimum-black-key C versions).
 *
 * Ported from matricks (TuningScales.cs): for every scale in Kala's library,
 * search every mode rotation x every n-key subset of the 12 chromatic keys,
 * with degree 1 fixed on C. Score: fewest black keys, then keep the original
 * mode, then the smallest worst bend, then the smallest total bend. Every
 * candidate must keep all offsets inside the module's -64..+63 cent window.
 *
 * The dialog lists one entry per scale; selecting one sends the 12
 * SCALE TUNING parameters (F0 43 10 57 08 00 <0x41+n> <0x40+cents> F7) on
 * the configured MIDI output, 50 ms apart. Nothing is stored: the module
 * keeps the tuning until it is changed or powered off.
 *
 * Note: Kala's own playback drives pitch bend computed against 12-ET, so a
 * non-ET module tuning stacks with it. Equal Temperament resets the module.
 */
class Vl70mTuningDialog : public QDialog
{
    Q_OBJECT

public:
    explicit Vl70mTuningDialog(QWidget *parent = nullptr);
    ~Vl70mTuningDialog() override;

protected:
    // All terminations route through here: finish an in-flight send so the
    // module is never left with a half-written tuning.
    void done(int result) override;

private slots:
    void onScaleChanged(int index);
    void onSendTick();

private:
    void startSend(const Vl70mTuning::Entry &entry);
    void stopSend();

    QVector<Vl70mTuning::Entry> m_entries;
    QComboBox *m_scaleCombo = nullptr;
    QPlainTextEdit *m_table = nullptr;
    QLabel *m_status = nullptr;
    QTimer *m_sendTimer = nullptr;
    RtMidiOut *m_out = nullptr;
    std::vector<std::vector<unsigned char>> m_pending;
    int m_pendingIndex = 0;
    QString m_pendingName;
};

#endif // VL70MTUNINGDIALOG_H
