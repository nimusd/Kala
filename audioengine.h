#ifndef AUDIOENGINE_H
#define AUDIOENGINE_H

#include "harmonicgenerator.h"
#include "sounitgraph.h"
#include "note.h"
#include "midioutput.h"  // MidiEvent
#include <RtAudio.h>
#include <memory>
#include <atomic>
#include <array>
#include <mutex>
#include <cstdint>
#include <vector>
#include <QStringList>
#include <QVector>
#include <QMap>
#include <QSet>
#include <QObject>
#include <QList>
#include <QTimer>
#include "rendersegment.h"

// Forward declarations
class Track;
class MidiStreamPlayer;

// One entry of the bake-wide reset union (rows architecture): an active row's
// neutral value, used for play-start neutrals and closeMidiOut resets.
struct MidiResetRow {
    int kind = 0;              // 0 = CC, 1 = NRPN
    int cc = -1;               // CC rows
    int msb = -1, lsb = -1;    // NRPN rows
    int neutral = 64;
};

#ifdef _WIN32
class AudioDeviceNotifier;
#endif

/**
 * AudioEngine - RTAudio wrapper for real-time synthesis (Phase 3)
 *
 * Manages audio stream and connects HarmonicGenerator to output.
 * Supports multiple tracks, each with its own sounit graph.
 *
 * Each track (identified by trackIndex) can have its own SounitGraph.
 * During rendering, notes use the graph associated with their trackIndex.
 */
class AudioEngine : public QObject
{
    Q_OBJECT

public:
    AudioEngine();
    ~AudioEngine();

    // Audio stream control
    bool initialize(unsigned int sampleRate = 44100, unsigned int bufferFrames = 256);
    void shutdown();
    bool isRunning() const;

    /**
     * Reopen the audio stream at a new sample rate (same device).
     * Stops any running playback (emits playbackStopRequested) and closes the
     * MIDI port, then reopens at the requested rate. On failure the previous
     * rate is restored and false is returned.
     */
    bool setSampleRate(unsigned int newRate);

    // Note playback (simple gate on/off for now)
    void playNote(const Note& note);
    void stopNote();

    // Pre-rendering (render notes to buffer, then play from buffer) - LEGACY segment-based
    void renderNotes(const QVector<Note>& notes, int maxNotes = -1);  // -1 = all notes
    void playRenderedBuffer(double startTimeMs = 0.0);  // Start playback from specific time position
    bool isPlayingBuffer() const { return useRenderBuffer.load() || useTrackPlayback.load(); }

    // Track-based playback (NEW - note-based rendering)
    /**
     * Start playback from tracks using note-based rendering
     * Each track provides pre-rendered note audio via getMixedBuffer().
     *
     * @param tracks List of tracks to play from (must have been pre-rendered)
     * @param startTimeMs Start time in milliseconds
     * @param forceMidiTrack Track whose MIDI plays even though it has a clip
     *        (the bake pass re-records this track, so the module must sound)
     */
    void playFromTracks(const QList<Track*> &tracks, double startTimeMs = 0.0,
                        Track *forceMidiTrack = nullptr);

    /**
     * Stop track-based playback
     */
    void stopTrackPlayback();

    /**
     * Check if track-based playback is active
     */
    bool isPlayingFromTracks() const { return useTrackPlayback.load(); }

    /**
     * Get current playback time in milliseconds (for track-based playback)
     */
    double getTrackPlaybackTimeMs() const { return trackPlaybackTimeMs.load(); }

    /**
     * Get sample rate
     */
    unsigned int getSampleRate() const { return sampleRate; }

    // Graph-based synthesis (multi-track support)
    bool buildGraph(class Canvas *canvas, int trackIndex);  // Build graph for specific track
    void clearGraph(int trackIndex);   // Clear graph for specific track
    void clearAllGraphs();              // Clear all track graphs
    bool hasGraph(int trackIndex) const;  // Check if track has a valid graph

    // Parameter access
    HarmonicGenerator& getGenerator() { return generator; }

    // ---- Live monitor (Record VL70-m dialog) ----
    // Real-time monitoring of incoming WX5/VL70-m MIDI through a built-in
    // pure-sine voice or a cloned sounit graph. All setters run on the UI
    // thread; pushLiveMidiEvent() runs on the RtMidi callback thread and
    // hands events to the audio callback through a lock-free ring.
    void setLiveMonitorActive(bool active);
    bool isLiveMonitorActive() const { return m_liveActive.load(); }
    void setLiveMonitorSource(int source);  // 0 = sine, 1 = graph
    void setLiveMonitorGraph(SounitGraph *graphTemplate);  // clones; nullptr clears
    void setLiveMonitorPitchTable(const QVector<double> &hzByNote);
    void setLiveMonitorBendRange(double semitones);
    // Breath-to-volume sensitivity for the live monitor: volume =
    // breath^(1/sensitivity) — 0.5 = squared, 1.0 = linear, 2.0 = square root.
    void setLiveMonitorBreathSensitivity(double sensitivity);
    void pushLiveMidiEvent(unsigned char status, unsigned char data1, unsigned char data2);

    // Audio device change detection
    void startDeviceNotifier();
    void stopDeviceNotifier();

public slots:
    void onDefaultDeviceChanged();

signals:
    void audioDeviceChanged(QString deviceName);
    void audioDeviceError(QString msg);
    void playbackStopRequested();
    // Natural end of track playback (emitted from the audio callback after
    // the MIDI stream end-grace expires). KalaMain connects this to
    // stopTrackPlayback() - a queued connection, so the WinMM teardown runs
    // on the main thread, never in the callback.
    void trackPlaybackEnded();
    // Render progress signals
    void renderProgressChanged(int percentage);  // 0-100, emitted during renderNotes()
    void renderStarted();                        // Emitted when rendering begins
    void renderCompleted();                      // Emitted when rendering finishes

private:
    // RTAudio callback (must be static)
    static int audioCallback(void *outputBuffer, void *inputBuffer,
                            unsigned int nFrames, double streamTime,
                            RtAudioStreamStatus status, void *userData);

    RtAudio audioDevice;
    HarmonicGenerator generator;  // Fallback for direct playback
    QMap<int, SounitGraph*> trackGraphs;  // Graph-based synthesis (one per track)

    std::atomic<bool> gateOpen;  // Simple gate for now
    std::atomic<double> amplitude;  // Envelope state
    std::atomic<double> currentPitch;  // Current note pitch in Hz

    // Note timing for envelope engine
    std::atomic<double> noteDuration;  // Note duration in milliseconds
    std::atomic<uint64_t> noteStartSample;  // Sample number when note started
    std::atomic<uint64_t> currentSample;  // Current sample number (for timing)

    // Pre-rendered buffer playback (segment-based)
    std::vector<RenderSegment> renderSegments;  // Pre-rendered audio segments
    double segmentDurationMs;  // Duration of each segment in milliseconds (default: 1000ms)
    std::atomic<bool> useRenderBuffer;  // true = play from buffer, false = live synthesis
    std::atomic<size_t> renderPlaybackPosition;  // Current position in render buffer (global sample index)
    std::atomic<size_t> renderPlaybackSegmentIndex;  // Current segment being played
    std::mutex renderBufferMutex;  // Protect render buffer during creation/playback
    std::atomic<bool> renderCacheDirty;  // true = need to re-render, false = can reuse buffer
    QVector<Note> cachedNotes;  // The notes that were last rendered (for comparison)

    unsigned int sampleRate;
    bool initialized;
    std::mutex graphMutex;  // Protect graph access between audio thread and UI thread

    // Track-based playback (NEW - note-based rendering)
    QList<Track*> playbackTracks;           // Tracks to play from
    std::atomic<bool> useTrackPlayback;     // true = play from tracks, false = other modes
    std::atomic<double> trackPlaybackTimeMs; // Current playback position in milliseconds
    std::atomic<double> trackPlaybackEndMs;  // End time of composition (for auto-stop)
    std::mutex trackPlaybackMutex;          // Protect track list access

    // MIDI dispatch (Phase 3 - continuous pitch/breath streams from VL70-m graphs).
    // Events are baked at playFromTracks() time, serialized into a format-0
    // SMF and handed to a WinMM stream session (midistream.h) that plays them
    // on its own clock - the audio callback never touches MIDI (the old
    // callback dispatch burst messages into buffers and stuttered). All
    // WinMM calls run on the main thread.
    std::vector<MidiEvent> m_midiEvents;
    MidiStreamPlayer *m_midiStream = nullptr;
    // Set once by the callback when the end-grace expires, so
    // trackPlaybackEnded() fires exactly once per playback.
    std::atomic<bool> m_endCloseSignaled{false};

    // Rows architecture: union of active rows across the bake plus the
    // channels used, feeding the play-start neutrals and closeMidiOut.
    QVector<MidiResetRow> m_midiResetRows;
    QVector<int> m_midiChannelsUsed;  // deterministic order (no QSet)

    // Walk tracks and bake note on/off + resampled volume (CC7) and pitch bend
    // streams for notes whose variation graph contains a VL70-m container.
    // Per-note RPN 0,0 (bend sensitivity, matched to the note's pitch
    // excursion) is baked into the stream before each note-on. Rows
    // architecture: each active parameter row (element CCs, NRPN part
    // offsets, breath/expression) streams its own curve on its own grid;
    // play-start neutrals open the bake and end-of-note neutrals close each
    // curve. The patch owns the CC assignments - no SysEx writes here.
    // Fills outEndMs with the last event time.
    // Tracks with a baked clip are frozen (their MIDI is skipped) except
    // forceMidiTrack, which is being re-recorded by the bake pass.
    void bakeMidiEvents(const QList<Track*> &tracks, double startTimeMs,
                        double &outEndMs, Track *forceMidiTrack = nullptr);

    // The stop reset (per-row neutrals + per-channel All Notes Off CC123),
    // built once per playback and handed to the stream session's stop().
    std::vector<std::vector<unsigned char>> buildMidiStopMessages() const;

    // Stop the stream session (reset neutrals + All Notes Off + handle
    // close), delete it, clear events and reset rows.
    void closeMidiOut();

    // Audio device change detection
    std::atomic<bool> m_deviceSwitchInProgress;
#ifdef _WIN32
    AudioDeviceNotifier *m_deviceNotifier;
#endif

    // ---- Live monitor state ----
    static constexpr int kLiveVoiceCount = 2;
    static constexpr uint32_t kLiveQueueSize = 256;  // power of two
    struct LiveMidiEvent {
        unsigned char status = 0;
        unsigned char data1 = 0;
        unsigned char data2 = 0;
    };
    struct LiveVoice {
        bool active = false;
        bool held = false;
        bool isLegato = false;
        bool tailMode = false;
        bool hasTail = false;
        int noteNumber = -1;
        double mappedHz = 440.0;
        double pitch = 440.0;
        double dyn = 0.0;      // per-voice breath level: 0 at note-on, follows breath
        double gate = 0.0;
        double progress = 0.0;
        double phase = 0.0;
        uint64_t age = 0;
        size_t tailSilenceRun = 0;
        size_t tailSamples = 0;
    };

    void mixLiveMonitor(float *buffer, unsigned int nFrames);
    void handleLiveMidiEvent(const LiveMidiEvent &ev, int source);
    int allocateLiveVoice();
    void resetLiveVoices();
    void clearLiveGraphs();

    // SPSC ring: MIDI callback thread writes, audio callback reads.
    std::array<LiveMidiEvent, kLiveQueueSize> m_liveQueue;
    std::atomic<uint32_t> m_liveQueueHead{0};
    std::atomic<uint32_t> m_liveQueueTail{0};
    std::atomic<bool> m_liveActive{false};
    std::atomic<bool> m_liveResetRequested{false};
    std::atomic<int> m_liveSource{0};
    std::atomic<double> m_liveBendRange{2.0};
    std::atomic<double> m_liveBreathSensitivity{1.0};
    std::array<std::atomic<double>, 128> m_livePitchHz;
    std::atomic<uint32_t> m_liveGraphGeneration{0};
    std::mutex m_liveMutex;
    std::array<SounitGraph*, kLiveVoiceCount> m_liveGraphs{{nullptr, nullptr}};

    // Audio-thread-only live monitor state.
    LiveVoice m_liveVoices[kLiveVoiceCount];
    int m_liveCurrentNote = -1;
    bool m_liveSawBreath = false;
    double m_liveBreath = 0.0;
    bool m_liveSawCc7 = false;
    double m_liveCc7 = 0.0;
    double m_liveBendSemis = 0.0;
    double m_liveSmoothedBend = 0.0;
    uint64_t m_liveAge = 0;
    int m_liveAudioSource = 0;
    uint32_t m_liveAudioGraphGen = 0;
    bool m_liveWasActive = false;
};

#endif // AUDIOENGINE_H
