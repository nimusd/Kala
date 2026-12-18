#ifndef MIDIINPUT_H
#define MIDIINPUT_H

#include <QString>
#include <QStringList>
#include <QVector>
#include <QMutex>
#include <QElapsedTimer>
#include <atomic>
#include <functional>
#include <vector>

class RtMidiIn;

// MIDI input helpers for recording external hardware (VL70-m).

// One captured channel message. timeNs is on the recorder's monotonic clock;
// the record pass subtracts its transport-start timestamp to place events.
struct MidiInputEvent {
    qint64 timeNs = 0;
    unsigned char status = 0;  // full status byte, channel included
    unsigned char data1 = 0;
    unsigned char data2 = 0;
};

namespace MidiInput {

// Names of all currently available MIDI input ports.
QStringList availablePorts();

// Configured input device name (QSettings key "midi/inputDevice").
// Empty if none has been chosen yet.
QString configuredDevice();

// Save the configured input device name.
void setConfiguredDevice(const QString &name);

} // namespace MidiInput

/**
 * Captures note on/off, control change, and pitch bend messages from a MIDI
 * input port. The RtMidi callback runs on its own thread; events are stored
 * under a mutex and drained on the UI thread when the take ends.
 */
class MidiInputRecorder
{
public:
    MidiInputRecorder();
    ~MidiInputRecorder();

    // Opens the named port (or the first available one when empty) and starts
    // the take clock. Returns false and fills errorOut on failure.
    bool open(const QString &deviceName, QString *errorOut = nullptr);

    // Cancels the callback, closes the port, and stops the take clock.
    void close();

    bool isOpen() const { return m_in != nullptr; }

    // Monotonic take clock, in nanoseconds. Valid while open.
    qint64 elapsedNs() const;

    // Copies and clears the captured events (thread-safe).
    QVector<MidiInputEvent> takeEvents();

    // Optional live sink invoked on the RtMidi callback thread for every
    // captured message (the AudioEngine's live monitor uses this). Set it
    // before open(); it is read on the callback thread without locking.
    void setEventSink(std::function<void(const MidiInputEvent &)> sink)
    {
        m_sink = std::move(sink);
    }

    // When false, events are still forwarded to the sink but not stored for
    // take conversion (monitor-only listening). Thread-safe; default true.
    void setCapturing(bool on) { m_capturing.store(on, std::memory_order_relaxed); }

    QString deviceName() const { return m_deviceName; }

private:
    static void callback(double timeStamp, std::vector<unsigned char> *message,
                         void *userData);
    void onMessage(const std::vector<unsigned char> &message);

    RtMidiIn *m_in = nullptr;
    QElapsedTimer m_clock;
    mutable QMutex m_mutex;
    QVector<MidiInputEvent> m_events;
    QString m_deviceName;
    std::function<void(const MidiInputEvent &)> m_sink;
    std::atomic<bool> m_capturing{true};
};

#endif // MIDIINPUT_H
