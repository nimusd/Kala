#include "vl70mtuningdialog.h"
#include "midioutput.h"
#include <RtMidi.h>
#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QFontDatabase>
#include <QTimer>
#include <QDebug>



Vl70mTuningDialog::Vl70mTuningDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle("VL70-m Scale Tuning");
    resize(700, 580);

    m_entries = Vl70mTuning::buildEntries();

    QLabel *intro = new QLabel(
        "Choose a scale to send its 12 VL70-m SCALE TUNING parameters. Each "
        "entry is the mode/key mapping with the fewest black keys that keeps "
        "every degree inside the module's ±64¢ range; black keys and unused "
        "white keys stay at 12-ET.");
    intro->setWordWrap(true);

    m_scaleCombo = new QComboBox();
    m_scaleCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_scaleCombo->setMinimumContentsLength(36);
    m_scaleCombo->addItem("Choose a scale…");
    for (const Vl70mTuning::Entry &entry : m_entries)
        m_scaleCombo->addItem(entry.name);

    m_table = new QPlainTextEdit();
    m_table->setReadOnly(true);
    m_table->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(10);
    m_table->setFont(mono);
    m_table->setPlaceholderText("Choose a scale to see its key map.");

    m_status = new QLabel("No tuning sent yet.");
    m_status->setWordWrap(true);

    QLabel *warning = new QLabel(
        "SCALE TUNING retunes the module's own keys. Kala's playback drives "
        "pitch bend computed against 12-ET, so a non-ET tuning stacks with it "
        "— select Equal Temperament to reset the module before playing a "
        "Kala piece.");
    warning->setStyleSheet("color: gray; font-size: 10px;");
    warning->setWordWrap(true);

    QFormLayout *form = new QFormLayout();
    form->addRow("Scale:", m_scaleCombo);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(intro);
    mainLayout->addLayout(form);
    mainLayout->addWidget(m_table, 1);
    mainLayout->addWidget(m_status);
    mainLayout->addWidget(warning);
    mainLayout->addWidget(buttons);

    m_sendTimer = new QTimer(this);
    m_sendTimer->setInterval(50);  // let the unit swallow each parameter change
    connect(m_sendTimer, &QTimer::timeout, this, &Vl70mTuningDialog::onSendTick);

    connect(m_scaleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &Vl70mTuningDialog::onScaleChanged);
}

Vl70mTuningDialog::~Vl70mTuningDialog()
{
    stopSend();
}

void Vl70mTuningDialog::done(int result)
{
    // Closing during the 50 ms-spaced sequence would leave the module with
    // only part of the new tuning. Push the rest out back to back (the port
    // queues them); 12 short SysEx messages are well inside its buffer.
    if (m_out) {
        for (; m_pendingIndex < static_cast<int>(m_pending.size()); ++m_pendingIndex) {
            try {
                m_out->sendMessage(&m_pending[m_pendingIndex]);
            } catch (RtMidiError &) {
                break;
            }
        }
    }
    stopSend();
    QDialog::done(result);
}

void Vl70mTuningDialog::onScaleChanged(int index)
{
    if (index <= 0) {  // placeholder "Choose a scale…"
        stopSend();
        m_table->clear();
        return;
    }

    const Vl70mTuning::Entry &entry = m_entries[index - 1];
    m_table->setPlainText(Vl70mTuning::tableText(entry));
    // Remember the selection so the MIDI recorder can default its pitch
    // mapping to the tuning the module is actually using.
    Vl70mTuning::saveLastEntry(entry);
    startSend(entry);
}

void Vl70mTuningDialog::startSend(const Vl70mTuning::Entry &entry)
{
    stopSend();

    // 12 bytes for the VL70m, index 0 = C ... 11 = B, 0x40 = 12-ET.
    QVector<int> values(12, 0x40);
    for (int d = 0; d < entry.keys.size(); ++d)
        values[entry.keys[d]] = 0x40 + Vl70mTuning::clampOffset(entry.offsets[d]);

    m_pending.clear();
    for (int key = 0; key < 12; ++key) {
        // Table 7, SCALE TUNING: address 08 00 41+bass ... 08 00 4C.
        QByteArray address;
        address.append(static_cast<char>(0x08));
        address.append(static_cast<char>(0x00));
        address.append(static_cast<char>(0x41 + key));
        const QByteArray data(1, static_cast<char>(values[key]));
        m_pending.push_back(MidiOutput::parameterChange(address, data));
    }
    m_pendingIndex = 0;
    m_pendingName = entry.name;

    m_out = new RtMidiOut();
    QString error;
    if (!MidiOutput::openConfiguredPort(*m_out, &error)) {
        delete m_out;
        m_out = nullptr;
        m_pending.clear();
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText(error);
        return;
    }

    m_status->setStyleSheet("");
    m_status->setText(QString("Sending 12 SCALE TUNING messages — %1…")
                          .arg(entry.name));
    m_sendTimer->start();
}

void Vl70mTuningDialog::onSendTick()
{
    if (!m_out || m_pendingIndex >= static_cast<int>(m_pending.size())) {
        stopSend();
        return;
    }

    try {
        m_out->sendMessage(&m_pending[m_pendingIndex]);
    } catch (RtMidiError &e) {
        stopSend();
        m_status->setStyleSheet("color: #b00020;");
        m_status->setText(QString("MIDI send failed: %1")
                              .arg(QString::fromStdString(e.what())));
        return;
    }

    ++m_pendingIndex;
    if (m_pendingIndex >= static_cast<int>(m_pending.size())) {
        const QString name = m_pendingName;
        stopSend();
        m_status->setStyleSheet("");
        m_status->setText(QString("Sent 12 SCALE TUNING messages — %1.").arg(name));
    }
}

void Vl70mTuningDialog::stopSend()
{
    if (m_sendTimer)
        m_sendTimer->stop();
    m_pending.clear();
    m_pendingIndex = 0;

    if (m_out) {
        try {
            m_out->closePort();
        } catch (RtMidiError &) {
            // Port already gone; nothing left to close.
        }
        delete m_out;
        m_out = nullptr;
    }
}
