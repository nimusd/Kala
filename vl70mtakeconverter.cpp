#include "vl70mtakeconverter.h"
#include "track.h"
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace Vl70mTakeConverter {

namespace {

// Value of a sorted (timeMs, value) history at a given time: the last point
// at or before it, or fallback when none.
int valueAt(const QVector<QPair<double, int>> &points, double ms, int fallback)
{
    int value = fallback;
    for (const QPair<double, int> &p : points) {
        if (p.first > ms) break;
        value = p.second;
    }
    return value;
}

struct RawNote {
    double startMs = 0.0;
    double endMs = 0.0;
    int noteNumber = 69;
    int velocity = 100;
    double keyHz = 440.0;
    bool legato = false;  // note-on arrived while the previous note was held
};

// Builds a note-local curve from a CC history. Returns false when the history
// has no value at or inside the note.
bool buildCcCurve(const QVector<QPair<double, int>> &points,
                  double startMs, double endMs, double duration, Curve *curve)
{
    if (points.isEmpty() || duration <= 0.0)
        return false;

    int startValue = valueAt(points, startMs, -1);
    QVector<QPair<double, double>> samples;  // ms, 0..1
    if (startValue >= 0)
        samples.append({startMs, startValue / 127.0});
    for (const QPair<double, int> &p : points) {
        if (p.first <= startMs) continue;
        if (p.first >= endMs) break;
        if (startValue < 0) {
            startValue = p.second;
            samples.append({startMs, p.second / 127.0});  // hold back to start
        }
        samples.append({p.first, p.second / 127.0});
    }
    if (samples.isEmpty())
        return false;

    const int endValue = valueAt(points, endMs, startValue);
    samples.append({endMs, endValue / 127.0});

    for (const QPair<double, double> &s : samples) {
        const double t = qBound(0.0, (s.first - startMs) / duration, 1.0);
        curve->addPoint(t, s.second);
    }
    curve->sortPoints();
    return !curve->isEmpty();
}

// A recorded legato phrase keeps the performance's own breath shape. The
// renderer and canvas play/display a legato chain through ONE phrase-wide
// legato curve; without a stored curve they fall back to
// Track::defaultLegatoCurve, which samples each member at 25% and smooths
// the breath nuances away. Laying every member's recorded dynamics curve
// end-to-end on the chain timeline and storing that as the phrase curve
// preserves the take's breath exactly (and matches each note's own curve).
void materializeRecordedLegatoCurves(QVector<Note> &notes)
{
    const QVector<Track::LegatoChainInfo> chains = Track::computeLegatoChains(notes);
    for (int head = 0; head < notes.size(); ++head) {
        if (chains[head].chainFirst != head || chains[head].chainLast == head)
            continue;

        QVector<int> members;
        for (int i = 0; i < notes.size(); ++i)
            if (chains[i].chainFirst == head) members.append(i);
        std::sort(members.begin(), members.end(), [&notes](int a, int b) {
            return notes[a].getStartTime() < notes[b].getStartTime();
        });
        if (members.size() < 2) continue;

        const double chainStart = notes[members.first()].getStartTime();
        const double chainSpan = notes[members.last()].getEndTime() - chainStart;
        if (chainSpan <= 0.0) continue;

        Curve phraseCurve;
        for (int idx : members) {
            const Note &n = notes[idx];
            const double t0 = (n.getStartTime() - chainStart) / chainSpan;
            const double t1 = (n.getEndTime() - chainStart) / chainSpan;
            const Curve &dyn = n.getDynamicsCurve();
            if (dyn.isEmpty()) {
                const double v = n.getDynamics();
                phraseCurve.addPoint(t0, v);
                phraseCurve.addPoint(t1, v);
            } else {
                for (const Curve::Point &p : dyn.getPoints())
                    phraseCurve.addPoint(t0 + p.time * (t1 - t0), p.value);
            }
        }
        phraseCurve.sortPoints();
        if (phraseCurve.isEmpty()) continue;

        // Replicated on every member, like ApplyLegatoCurveCommand does.
        for (int idx : members) {
            notes[idx].setLegatoCurve(phraseCurve);
            notes[idx].setRenderDirty(true);
        }
    }
}

} // namespace

QVector<Note> buildNotes(
    const QVector<MidiInputEvent> &events, qint64 t0Ns,
    double transportStartMs, double stopMs, double bendRangeSemitones,
    const QVector<CcRow> &rows,
    const std::function<double(int midiNote, double keyHz, double atMs)> &mapPitch,
    int trackIndex, int variationIndex, QStringList *capturedRows)
{
    QVector<Note> notes;
    QVector<QPair<double, int>> bendHistory;            // ms, 14-bit bend
    QHash<int, QVector<QPair<double, int>>> ccHistory;  // cc, (ms, value)

    struct ActiveNote {
        bool on = false;
        bool legato = false;  // this note began while the previous one was held
        double startMs = 0.0;
        int noteNumber = 69;
        int velocity = 100;
    };
    ActiveNote active[16];
    QVector<RawNote> raws;

    auto closeNote = [&](int channel, double atMs) {
        ActiveNote &a = active[channel];
        if (!a.on) return;
        a.on = false;
        RawNote raw;
        raw.startMs = a.startMs;
        raw.endMs = qMax(atMs, a.startMs + 1.0);
        raw.noteNumber = a.noteNumber;
        raw.velocity = a.velocity;
        raw.keyHz = 440.0 * std::pow(2.0, (raw.noteNumber - 69) / 12.0);
        raw.legato = a.legato;
        raws.append(raw);
    };

    double lastMs = 0.0;
    for (const MidiInputEvent &event : events) {
        const double ms = static_cast<double>(event.timeNs - t0Ns) / 1e6;
        // The recorder is closed just after the stop timestamp; anything that
        // slipped in after the stop is not part of the take.
        if (ms > stopMs)
            break;
        lastMs = qMax(lastMs, ms);
        const unsigned char type = event.status & 0xF0;
        const int channel = event.status & 0x0F;

        if (type == 0xB0) {  // control change
            ccHistory[event.data1].append({ms, event.data2});
            continue;
        }
        if (type == 0xE0) {  // pitch bend
            bendHistory.append({ms, event.data1 | (event.data2 << 7)});
            continue;
        }
        if (type != 0x80 && type != 0x90)
            continue;

        const bool noteOn = (type == 0x90 && event.data2 > 0);
        if (noteOn) {
            if (ms < 0.0)
                continue;  // already sounding before the take
            // A note-on while the previous note is still sounding is the WX5's
            // legato transition: the new note carries the articulation flag so
            // the MIDI bake keeps the module sounding across the boundary.
            const bool legato = active[channel].on;
            closeNote(channel, ms);  // monophonic module: new note closes the old
            ActiveNote &a = active[channel];
            a.on = true;
            a.legato = legato;
            a.startMs = ms;
            a.noteNumber = event.data1;
            a.velocity = event.data2;
        } else {
            // A legato transition may deliver the previous note's off AFTER
            // the new note-on reached us. Only a note-off matching the
            // sounding note number closes it; the stale one is ignored (the
            // previous note was already closed at the new note-on).
            ActiveNote &a = active[channel];
            if (a.on && event.data1 == a.noteNumber)
                closeNote(channel, ms);
        }
    }

    const double endOfTakeMs = qMax(stopMs, lastMs);
    for (int channel = 0; channel < 16; ++channel)
        closeNote(channel, endOfTakeMs);

    std::sort(raws.begin(), raws.end(),
              [](const RawNote &a, const RawNote &b) { return a.startMs < b.startMs; });

    QSet<QString> capturedSet;

    for (const RawNote &raw : raws) {
        if (raw.startMs < 0.0)
            continue;
        const double duration = raw.endMs - raw.startMs;
        if (duration <= 0.0 || raw.keyHz <= 0.0)
            continue;

        const double startAbs = transportStartMs + raw.startMs;

        // The key (not the bend) identifies the degree. mapPitch either runs
        // it through the module tuning's key map (exact tuned scale pitch) or
        // snaps it to the project scale; the bend is rebased onto the result.
        const double mapped = mapPitch ? mapPitch(raw.noteNumber, raw.keyHz, startAbs)
                                       : raw.keyHz;
        const double basePitch = (mapped > 0.0) ? mapped : raw.keyHz;
        const double factor = basePitch / raw.keyHz;

        Note note(startAbs, duration, basePitch,
                  qBound(0.05, raw.velocity / 127.0, 1.0));
        note.setTrackIndex(trackIndex);
        note.setVariationIndex(variationIndex);
        note.setLegato(raw.legato);
        note.setRenderDirty(true);

        // Pitch curve from bend (relative motion preserved around the snapped
        // degree). A flat, centred performance leaves no curve.
        if (bendRangeSemitones > 0.0 && !bendHistory.isEmpty()) {
            auto hzForBend = [&](int bend) {
                const double semitones =
                    (bend - 8192) / 8192.0 * bendRangeSemitones;
                return raw.keyHz * std::pow(2.0, semitones / 12.0) * factor;
            };

            QVector<QPair<double, double>> pitchSamples;  // ms, Hz
            const int startBend = valueAt(bendHistory, raw.startMs, 8192);
            pitchSamples.append({raw.startMs, hzForBend(startBend)});
            for (const QPair<double, int> &p : bendHistory) {
                if (p.first <= raw.startMs) continue;
                if (p.first >= raw.endMs) break;
                pitchSamples.append({p.first, hzForBend(p.second)});
            }
            pitchSamples.append({raw.endMs,
                                 hzForBend(valueAt(bendHistory, raw.endMs, startBend))});

            bool varies = false;
            for (const QPair<double, double> &s : pitchSamples) {
                if (qAbs(s.second - basePitch) > basePitch * 0.0003) {  // ~0.5 cent
                    varies = true;
                    break;
                }
            }
            if (varies) {
                Curve pitchCurve;
                for (const QPair<double, double> &s : pitchSamples) {
                    const double t = qBound(0.0, (s.first - raw.startMs) / duration, 1.0);
                    pitchCurve.addPoint(t, s.second);
                }
                pitchCurve.sortPoints();
                note.setPitchCurve(pitchCurve);
            }
        }

        // Dynamics: the WX5 controls amplitude with breath (CC2), so CC2 is
        // the primary dynamics source. The volume row's CC7 is only a fallback
        // for notes with no breath data; velocity is the base fallback.
        bool dynamicsSet = false;
        const auto breathIt = ccHistory.constFind(2);
        if (breathIt != ccHistory.constEnd()) {
            Curve curve;
            if (buildCcCurve(breathIt.value(), raw.startMs, raw.endMs, duration, &curve)) {
                note.setDynamicsCurve(curve);
                capturedSet.insert(QStringLiteral("dynamics"));
                dynamicsSet = true;
            }
        }
        if (!dynamicsSet) {
            for (const CcRow &row : rows) {
                if (!row.isVolume)
                    continue;
                const auto it = ccHistory.constFind(row.cc);
                if (it == ccHistory.constEnd())
                    continue;
                Curve curve;
                if (buildCcCurve(it.value(), raw.startMs, raw.endMs, duration, &curve)) {
                    note.setDynamicsCurve(curve);
                    capturedSet.insert(QStringLiteral("dynamics"));
                }
                break;
            }
        }

        // Every other active CC row -> its named expressive curve. The breath
        // row still gets its CC2 curve, so playback streams the actual breath
        // stream as well. The bake maps 0..1 back to CC 0..127.
        for (const CcRow &row : rows) {
            if (row.isVolume)
                continue;  // dynamics handled above
            const auto it = ccHistory.constFind(row.cc);
            if (it == ccHistory.constEnd())
                continue;
            Curve curve;
            if (!buildCcCurve(it.value(), raw.startMs, raw.endMs, duration, &curve))
                continue;
            note.upsertExpressiveCurve(row.name, curve);
            capturedSet.insert(row.name);
        }

        notes.append(note);
    }

    std::sort(notes.begin(), notes.end(), [](const Note &a, const Note &b) {
        return a.getStartTime() < b.getStartTime();
    });

    materializeRecordedLegatoCurves(notes);

    if (capturedRows) {
        capturedRows->clear();
        for (const CcRow &row : rows) {
            const QString name = row.isVolume ? QStringLiteral("dynamics") : row.name;
            if (capturedSet.contains(name) && !capturedRows->contains(name))
                capturedRows->append(name);
        }
    }

    return notes;
}

} // namespace Vl70mTakeConverter
