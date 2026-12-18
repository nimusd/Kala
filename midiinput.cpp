#include "midiinput.h"
#include <QSettings>
#include <QMutexLocker>
#include <QDebug>
#include <RtMidi.h>

namespace MidiInput {

QStringList availablePorts()
{
    QStringList names;
    try {
        RtMidiIn midiIn;
        for (unsigned int i = 0; i < midiIn.getPortCount(); ++i)
            names << QString::fromStdString(midiIn.getPortName(i));
    } catch (RtMidiError &e) {
        qWarning() << "MidiInput: could not enumerate ports:" << e.what();
    }
    return names;
}

QString configuredDevice()
{
    QSettings s;
    return s.value("midi/inputDevice").toString();
}

void setConfiguredDevice(const QString &name)
{
    QSettings s;
    s.setValue("midi/inputDevice", name);
}

} // namespace MidiInput

MidiInputRecorder::MidiInputRecorder() = default;

MidiInputRecorder::~MidiInputRecorder()
{
    close();
}

bool MidiInputRecorder::open(const QString &deviceName, QString *errorOut)
{
    close();

    const QStringList ports = MidiInput::availablePorts();
    if (ports.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No MIDI input ports found.");
        return false;
    }

    int portIndex = -1;
    if (!deviceName.isEmpty()) {
        portIndex = ports.indexOf(deviceName);
        if (portIndex < 0) {
            if (errorOut) *errorOut =
                QStringLiteral("MIDI input device \"%1\" is not available.\n\n"
                               "Available ports:\n%2").arg(deviceName, ports.join("\n"));
            return false;
        }
    } else {
        portIndex = 0;
    }

    try {
        m_in = new RtMidiIn();
        m_in->ignoreTypes(true, true, true);  // sysex, timing, active sensing
        m_in->setCallback(&MidiInputRecorder::callback, this);
        m_in->openPort(static_cast<unsigned int>(portIndex));
    } catch (RtMidiError &e) {
        if (m_in) {
            try { m_in->closePort(); } catch (RtMidiError &) {}
            delete m_in;
            m_in = nullptr;
        }
        if (errorOut) *errorOut = QStringLiteral("Could not open MIDI input port:\n%1").arg(e.what());
        return false;
    }

    m_deviceName = ports.value(portIndex);
    {
        QMutexLocker lock(&m_mutex);
        m_events.clear();
    }
    m_clock.start();
    qDebug() << "MidiInput: recording from" << portIndex << m_deviceName;
    return true;
}

void MidiInputRecorder::close()
{
    if (!m_in) return;

    // Stop delivery before destroying the port: the callback runs on RtMidi's
    // own thread and must not touch this object afterwards.
    try { m_in->cancelCallback(); } catch (RtMidiError &) {}
    try { m_in->closePort(); } catch (RtMidiError &) {}
    delete m_in;
    m_in = nullptr;
    qDebug() << "MidiInput: closed" << m_deviceName;
}

qint64 MidiInputRecorder::elapsedNs() const
{
    return m_clock.isValid() ? m_clock.nsecsElapsed() : 0;
}

QVector<MidiInputEvent> MidiInputRecorder::takeEvents()
{
    QMutexLocker lock(&m_mutex);
    QVector<MidiInputEvent> events = m_events;
    m_events.clear();
    return events;
}

void MidiInputRecorder::callback(double /*timeStamp*/,
                                 std::vector<unsigned char> *message,
                                 void *userData)
{
    auto *self = static_cast<MidiInputRecorder *>(userData);
    if (self && message && !message->empty())
        self->onMessage(*message);
}

void MidiInputRecorder::onMessage(const std::vector<unsigned char> &message)
{
    // Note on with velocity 0 is a note off on the wire; keep it as-is and let
    // the take converter normalise it.
    const unsigned char status = message[0];
    const unsigned char type = status & 0xF0;
    if (type != 0x80 && type != 0x90 && type != 0xB0 && type != 0xE0)
        return;
    if (message.size() < 3)
        return;

    MidiInputEvent event;
    event.timeNs = m_clock.nsecsElapsed();
    event.status = status;
    event.data1 = message[1];
    event.data2 = message[2];

    // Live monitor path first: lock-free hand-off to the audio callback.
    if (m_sink)
        m_sink(event);

    if (!m_capturing.load(std::memory_order_relaxed))
        return;

    QMutexLocker lock(&m_mutex);
    m_events.append(event);
}
