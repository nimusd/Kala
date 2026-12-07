#ifndef VL70MTAKECONVERTER_H
#define VL70MTAKECONVERTER_H

#include <QVector>
#include <QString>
#include <QStringList>
#include <functional>
#include "note.h"
#include "midiinput.h"

/**
 * Converts captured VL70-m MIDI input into Kala notes.
 *
 * Note on/off pairs become notes whose key pitch is mapped by the caller:
 * either through the module tuning's key map (key -> exact tuned scale
 * pitch) or by snapping to the project scale. Pitch bend becomes a pitch
 * curve rebased onto the mapped pitch, so glides and vibrato survive.
 * Breath CC2 becomes the note's dynamics (the WX5 controls amplitude with
 * breath); the volume row's CC7 is the fallback for notes with no breath
 * data. Every active CC row also becomes its named expressive curve,
 * including the breath row - so CC2 is still streamed on playback. Values
 * are stored 0..1; the VL70-m bake maps them back to CC 0..127.
 *
 * The module is monophonic: a new note-on closes the previous note at that
 * instant. Pure function — no UI, no score dependency.
 */
namespace Vl70mTakeConverter {

struct CcRow {
    int cc = -1;
    QString name;        // row key / expressive curve name
    bool isVolume = false;
};

// Event times are on the recorder's monotonic clock; t0Ns is the transport-
// start timestamp. transportStartMs is added to the event times so notes land
// at their score positions. mapPitch(midiNote, keyHz, absoluteStartMs) returns
// the sounding pitch for a played key (module tuning key map, project-scale
// snap, or identity).
QVector<Note> buildNotes(
    const QVector<MidiInputEvent> &events, qint64 t0Ns,
    double transportStartMs, double stopMs, double bendRangeSemitones,
    const QVector<CcRow> &rows,
    const std::function<double(int midiNote, double keyHz, double atMs)> &mapPitch,
    int trackIndex, int variationIndex,
    QStringList *capturedRows = nullptr);

} // namespace Vl70mTakeConverter

#endif // VL70MTAKECONVERTER_H
