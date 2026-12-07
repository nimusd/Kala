#ifndef VL70MTUNING_H
#define VL70MTUNING_H

#include <QString>
#include <QStringList>
#include <QVector>

class Scale;

/**
 * VL70-m scale-tuning tables, ported from matricks (TuningScales.cs).
 *
 * For every scale in Kala's library the minimum-black-key mode/key mapping is
 * computed: every mode rotation x every n-key subset of the 12 chromatic
 * keys, degree 1 fixed on C. Score: fewest black keys, then keep the original
 * mode, then the smallest worst bend, then the smallest total bend; all
 * offsets must fit the module's -64..+63 cent window.
 *
 * Shared by the Scale Tuning dialog (which sends the 12 parameters) and the
 * MIDI recorder (which uses the key map to turn a played key back into the
 * scale pitch the module actually sounded).
 */
namespace Vl70mTuning {

struct Entry {
    QString name;
    QString category;
    int scaleId = -1;              // Kala Scale id
    int modeStart = 0;             // 0-based source degree made the tonic
    int blackKeys = 0;
    QVector<int> keys;             // one chromatic key per degree
    QVector<QString> degreeNames;  // rotated degree names
    QVector<double> cents;         // rotated pitches, cents from the tonic
    QVector<int> offsets;          // cents offset from each key
    bool fits = true;              // all offsets inside -64..+63
};

// One entry per scale in Scale::getAllScales(), in library order.
QVector<Entry> buildEntries();

// Find an entry by its source scale id and mode start; -1 when absent.
int findEntryIndex(const QVector<Entry> &entries, int scaleId, int modeStart);

// The VL70-m SCALE TUNING value is 64 + cents, cents range -64..+63.
int clampOffset(int off);

// Sounding pitch of a played MIDI note under this tuning: the key's 12-ET
// pitch plus its degree offset. Keys not in the map stay at 12-ET (the module
// leaves them unretuned), so they return their plain key pitch.
double tunedPitchHz(int midiNote, const Entry &entry);

// White-key degree mapping ("C versions"): C -> degree 1, D -> 2, E -> 3,
// F -> 4, G -> 5, A -> 6, B -> 7 (5/6/12-degree scales use their own white
// key sets). The returned pitch is the project scale's degree pitch in the
// octave register anchored to the played note's C. Returns -1 when the key
// is not part of the mapping (e.g. a black key in a 7-degree scale) or the
// scale/base is unusable; the caller can then fall back to a scale snap.
double whiteKeyDegreePitchHz(int midiNote, const Scale &scale, double baseHz);

// The monospaced key map shown under the Scale Tuning dropdown.
QString tableText(const Entry &entry);

// Remember the scale last sent to the module (QSettings) and read its ids
// back. The MIDI recorder defaults its pitch mapping to this entry.
void saveLastEntry(const Entry &entry);
bool lastEntryIds(int *scaleId, int *modeStart);

} // namespace Vl70mTuning

#endif // VL70MTUNING_H
