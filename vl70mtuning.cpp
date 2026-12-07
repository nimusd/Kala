#include "vl70mtuning.h"
#include "scale.h"
#include <QSettings>
#include <climits>
#include <cmath>

namespace Vl70mTuning {

namespace {

const char *kKeyNames[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

const char *kKeyFlatNames[12] = {
    "C", "D♭", "D", "E♭", "E", "F", "G♭", "G", "A♭", "A", "B♭", "B"
};

// The white keys of the module's keyboard.
const int kWhiteKeys[7] = { 0, 2, 4, 5, 7, 9, 11 };

bool isWhiteKey(int key)
{
    return key == 0 || key == 2 || key == 4 || key == 5
        || key == 7 || key == 9 || key == 11;
}

// Kala's Scale ids are grouped by family in scale.cpp; only used for the
// table's category line.
QString categoryForId(int id)
{
    if (id <= 3)  return "Western";
    if (id <= 9)  return "Arab/Turkish · 24-TET";
    if (id <= 15) return "Indian";
    if (id <= 17) return "Indonesian";
    if (id == 18) return "Chinese";
    if (id == 19) return "Japanese";
    if (id <= 21) return "Western";
    if (id <= 26) return "Indian";
    if (id <= 29) return "Arab/Turkish · 24-TET";
    if (id <= 34) return "Persian";
    if (id <= 48) return "Western modes";
    return "Arab/Turkish · 5-limit";
}

double scaleCents(const Scale &scale, int degree)
{
    return 1200.0 * std::log2(scale.getRatio(degree));
}

// The scale re-expressed from modeStart, in cents from that degree.
QVector<double> rotatedCents(const Scale &scale, int modeStart)
{
    const int n = scale.getDegreeCount();
    QVector<double> pitches(n);
    const double tonic = scaleCents(scale, modeStart);
    for (int d = 0; d < n; ++d) {
        const int idx = (modeStart + d) % n;
        double c = scaleCents(scale, idx);
        if (idx < modeStart) c += 1200.0;
        pitches[d] = c - tonic;
    }
    return pitches;
}

int bitCount(int mask)
{
    int count = 0;
    while (mask != 0) { count += mask & 1; mask >>= 1; }
    return count;
}

QVector<int> maskToKeys(int mask, int count)
{
    QVector<int> keys(count);
    int j = 0;
    for (int k = 0; k < 12; ++k)
        if ((mask & (1 << k)) != 0) keys[j++] = k;
    return keys;
}

Entry findBestEntry(const Scale &scale)
{
    const int n = scale.getDegreeCount();

    Entry entry;
    entry.name = scale.getName();
    entry.category = categoryForId(scale.getScaleId());
    entry.scaleId = scale.getScaleId();

    int bestBlack = INT_MAX, bestPenalty = INT_MAX;
    int bestMax = INT_MAX, bestSum = INT_MAX, bestMode = INT_MAX;
    QVector<int> bestKeys;
    QVector<int> bestWanted;

    // Every mode rotation x every n-key subset of the 12 chromatic keys,
    // with degree 1 on C (mask bit 0 set). See matricks
    // FindBestAccidentalVersion for the scoring order.
    for (int mode = 0; mode < n; ++mode) {
        const QVector<double> pitches = rotatedCents(scale, mode);
        for (int mask = 0; mask < (1 << 12); ++mask) {
            if ((mask & 1) == 0) continue;       // degree 1 stays on C
            if (bitCount(mask) != n) continue;   // one key per degree

            const QVector<int> keys = maskToKeys(mask, n);
            QVector<int> wanted(n);
            bool fits = true;
            for (int d = 0; d < n; ++d) {
                wanted[d] = qRound(pitches[d] - 100.0 * keys[d]);
                if (wanted[d] < -64 || wanted[d] > 63) { fits = false; break; }
            }
            if (!fits) continue;

            int black = 0;
            for (int key : keys)
                if (!isWhiteKey(key)) ++black;

            int maxBend = 0, sumBend = 0;
            for (int w : wanted) {
                const int a = qAbs(w);
                if (a > maxBend) maxBend = a;
                sumBend += a;
            }
            const int penalty = (mode == 0) ? 0 : 1;

            const bool better =
                black < bestBlack ||
                (black == bestBlack && penalty < bestPenalty) ||
                (black == bestBlack && penalty == bestPenalty && maxBend < bestMax) ||
                (black == bestBlack && penalty == bestPenalty && maxBend == bestMax && sumBend < bestSum) ||
                (black == bestBlack && penalty == bestPenalty && maxBend == bestMax && sumBend == bestSum && mode < bestMode);
            if (!better) continue;

            bestBlack = black;
            bestPenalty = penalty;
            bestMax = maxBend;
            bestSum = sumBend;
            bestMode = mode;
            bestKeys = keys;
            bestWanted = wanted;
        }
    }

    if (bestKeys.isEmpty()) {
        // Safety net; the current scales all fit. Fall back to ascending
        // white keys so the entry can still be inspected and sent.
        entry.fits = false;
        entry.modeStart = 0;
        if (n >= 12) {
            for (int k = 0; k < 12; ++k) entry.keys.append(k);
        } else {
            for (int d = 0; d < n; ++d) entry.keys.append(kWhiteKeys[d]);
        }
        entry.cents = rotatedCents(scale, 0);
        entry.offsets.resize(n);
        for (int d = 0; d < n; ++d)
            entry.offsets[d] = qRound(entry.cents[d] - 100.0 * entry.keys[d]);
    } else {
        entry.modeStart = bestMode;
        entry.keys = bestKeys;
        entry.offsets = bestWanted;
        entry.cents = rotatedCents(scale, bestMode);
    }

    entry.degreeNames.resize(n);
    for (int d = 0; d < n; ++d) {
        const int idx = (entry.modeStart + d) % n;
        entry.degreeNames[d] = scale.getNoteName(idx);
    }

    entry.blackKeys = 0;
    for (int key : entry.keys)
        if (!isWhiteKey(key)) ++entry.blackKeys;

    return entry;
}

} // namespace

QVector<Entry> buildEntries()
{
    QVector<Entry> entries;
    const QVector<Scale> scales = Scale::getAllScales();
    entries.reserve(scales.size());
    for (const Scale &scale : scales)
        entries.append(findBestEntry(scale));
    return entries;
}

int findEntryIndex(const QVector<Entry> &entries, int scaleId, int modeStart)
{
    for (int i = 0; i < entries.size(); ++i) {
        if (entries[i].scaleId == scaleId && entries[i].modeStart == modeStart)
            return i;
    }
    return -1;
}

int clampOffset(int off)
{
    if (off > 63) return 63;
    if (off < -64) return -64;
    return off;
}

double tunedPitchHz(int midiNote, const Entry &entry)
{
    const double keyHz = 440.0 * std::pow(2.0, (midiNote - 69) / 12.0);
    const int keyPc = ((midiNote % 12) + 12) % 12;
    for (int d = 0; d < entry.keys.size(); ++d) {
        if (entry.keys[d] != keyPc)
            continue;
        const int off = clampOffset(entry.offsets[d]);
        return keyHz * std::pow(2.0, off / 1200.0);
    }
    // Unused keys stay at 12-ET on the module.
    return keyHz;
}

double whiteKeyDegreePitchHz(int midiNote, const Scale &scale, double baseHz)
{
    const int n = scale.getDegreeCount();
    const int pc = ((midiNote % 12) + 12) % 12;

    int degree = -1;
    QVector<int> whiteKeys;
    if (n == 7) {
        whiteKeys = {0, 2, 4, 5, 7, 9, 11};         // C D E F G A B
    } else if (n == 5) {
        whiteKeys = {0, 2, 4, 7, 9};                // C D E G A
    } else if (n == 6) {
        whiteKeys = {0, 2, 4, 5, 7, 9};             // C D E F G A
    } else if (n == 12) {
        degree = pc;                                // chromatic degree = key
    } else {
        return -1.0;
    }

    if (degree < 0) {
        degree = whiteKeys.indexOf(pc);
        if (degree < 0)
            return -1.0;  // black key outside this mapping
    }

    if (baseHz <= 0.0)
        return -1.0;
    const double ratio = scale.getRatio(degree);
    if (!(ratio > 0.0))
        return -1.0;

    // Scale octave register anchored to the played note's C: the C at or
    // below the played key chooses the octave of the project's base pitch.
    const int cMidi = midiNote - pc;
    const double cHz = 440.0 * std::pow(2.0, (cMidi - 69) / 12.0);
    const int octave = qRound(std::log2(cHz / baseHz));
    return baseHz * ratio * std::pow(2.0, octave);
}

QString tableText(const Entry &entry)
{
    QString text;

    const QString blackText = entry.blackKeys == 0
        ? QStringLiteral("no black keys")
        : QString("%1 black key%2")
              .arg(entry.blackKeys)
              .arg(entry.blackKeys == 1 ? "" : "s");

    text += QString("%1 — %2 — %3\n").arg(entry.name, blackText, entry.category);

    QStringList keyMap;
    for (int key : entry.keys)
        keyMap << QString::fromUtf8(kKeyNames[key]);
    text += QString("mode starts on degree %1 (%2); degree i is on the i-th key: %3.\n")
                .arg(entry.modeStart + 1)
                .arg(entry.degreeNames[0], keyMap.join(' '));
    text += QStringLiteral("black keys and unused white keys stay at 12-ET\n\n");

    text += QStringLiteral("key   degree  ratio          cents  wanted  sent\n");

    for (int d = 0; d < entry.keys.size(); ++d) {
        // Show flats where the degree uses a flat (E♭ reads better than D#).
        const QString &degreeName = entry.degreeNames[d];
        const int key = entry.keys[d];
        const QString keyName = (degreeName.contains(QChar('b'))
                                 || degreeName.contains(QChar(0x266D)))
            ? QString::fromUtf8(kKeyFlatNames[key])
            : QString::fromUtf8(kKeyNames[key]);

        const int wanted = entry.offsets[d];
        const int sent = clampOffset(wanted);

        const QString ratioStr = QString::number(
            std::pow(2.0, entry.cents[d] / 1200.0), 'f', 6);
        const QString centsStr = QString("%1¢").arg(entry.cents[d], 0, 'f', 1);
        const QString wantedStr = wanted >= 0 ? QString("+%1¢").arg(wanted)
                                              : QString("%1¢").arg(wanted);
        const QString sentStr = sent >= 0 ? QString("+%1¢").arg(sent)
                                          : QString("%1¢").arg(sent);

        QString row = QString("%1%2%3%4%5%6")
                          .arg(keyName, -6)
                          .arg(degreeName, -8)
                          .arg(ratioStr, -13)
                          .arg(centsStr, 8)
                          .arg(wantedStr, 8)
                          .arg(sentStr, 6);
        if (sent != wanted) {
            row += QString("  wanted %1¢ — sounds %2¢ %3")
                       .arg(wanted)
                       .arg(qAbs(sent - wanted))
                       .arg(sent > wanted ? "sharp" : "flat");
        }
        text += row;
        text += QLatin1Char('\n');
    }

    return text;
}

void saveLastEntry(const Entry &entry)
{
    QSettings s;
    s.setValue("vl70m/tuningScaleId", entry.scaleId);
    s.setValue("vl70m/tuningModeStart", entry.modeStart);
    s.setValue("vl70m/tuningName", entry.name);
}

bool lastEntryIds(int *scaleId, int *modeStart)
{
    QSettings s;
    if (!s.contains("vl70m/tuningScaleId") || !s.contains("vl70m/tuningModeStart"))
        return false;
    if (scaleId) *scaleId = s.value("vl70m/tuningScaleId").toInt();
    if (modeStart) *modeStart = s.value("vl70m/tuningModeStart").toInt();
    return true;
}

} // namespace Vl70mTuning
