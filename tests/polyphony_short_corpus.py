"""Fixed rapid-note split definitions and one-to-one short-note scoring.

Definitions are declared before tuning. Holdout uses different progressions and
seeds and two unseen timbres. No production thresholds enter the references.
"""
import math
import numpy as np

RHYTHMS = ('sixteenths', 'triplets', 'grace', 'dense')
SHORT_SECONDS = .1500001


def short_polyphony_cases(split):
    if split not in ('tuning', 'holdout'):
        raise ValueError('Expected tuning or holdout split')
    progressions = ['tune-original', 'tune-alternate'] if split == 'tuning' else ['holdout-minor', 'holdout-voicing']
    seeds = [370121, 370183] if split == 'tuning' else [690127, 690181]
    timbres = ['piano-warm', 'piano-bright'] + ([] if split == 'tuning' else ['electric-piano', 'plucked-guitar'])
    return [dict(split=split, timbre=timbre, progression=progression, seed=seeds[i],
                 rhythm=rhythm, decorated=True, corpusVersion=1)
            for timbre in timbres for i, progression in enumerate(progressions) for rhythm in RHYTHMS]


def short_notes(spec, chords):
    rng = np.random.default_rng(spec['seed'])
    notes = []

    def add(pitch, start, length):
        notes.append(dict(pitch=pitch, startBeat=start, lengthBeats=length, velocity=int(rng.integers(86, 113))))

    if spec['rhythm'] == 'sixteenths':
        # Sixteen 125 ms cells; articulated 110 ms chords, including repetitions.
        for i in range(16):
            for pitch in chords[i % len(chords)]:
                add(pitch, .5 + i * .25, .22)
    elif spec['rhythm'] == 'triplets':
        # Both eighth-note triplets (150 ms gates) and sixteenth triplets (75 ms).
        for i in range(12):
            for pitch in chords[i % len(chords)][:2]:
                add(pitch, .5 + i / 3, .30)
        for i in range(12):
            for pitch in chords[(i + 4) % len(chords)][:2]:
                add(pitch, 5 + i / 6, .15)
    elif spec['rhythm'] == 'grace':
        # Independent 60/70/80 ms grace attacks before a sustained chord tone;
        # an overlapping lower voice makes this a polyphonic transcription task.
        for i in range(8):
            chord = chords[i % len(chords)]
            start = .5 + i * 1.0
            add(chord[0] - 12, start, .85)
            add(chord[-1] + (1 if i % 2 else 2), start + .08, .12 + .02 * (i % 3))
            add(chord[-1], start + .26, .58)
    elif spec['rhythm'] == 'dense':
        # Sustained bass/chord voices overlap two independently attacked short
        # upper voices (up to seven concurrent notes), with staggered subdivisions.
        for i in range(8):
            chord = chords[(i + 4) % len(chords)]
            start = .5 + i * .75
            add(chord[0] - 12, start, .95)
            for pitch in chord:
                add(pitch, start, .62)
            for j in range(3):
                add(chord[-1] + 12 + (j % 2) * 2, start + j * .25, .20)
                add(chord[-2] + 12, start + j * .25 + .08, .16)
    else:
        raise ValueError(spec['rhythm'])
    notes.sort(key=lambda n: (n['startBeat'], n['pitch']))
    return notes, math.ceil(max(n['startBeat'] + n['lengthBeats'] for n in notes) + 3)


def rapid_metrics(reference, predicted, tolerance=.05):
    # Maximum-cardinality bipartite matching, exact pitch and unchanged onset
    # tolerance. Closely repeated grace attacks cannot consume one prediction
    # twice, and a greedy choice cannot lower the maximum possible recall.
    edges = [[j for j, p in enumerate(predicted) if p['pitch'] == r['pitch'] and
              abs(p['startSeconds'] - r['startSeconds']) <= tolerance] for r in reference]
    for i, choices in enumerate(edges):
        choices.sort(key=lambda j: abs(predicted[j]['startSeconds'] - reference[i]['startSeconds']))
    owners = {}

    def augment(i, visited):
        for j in edges[i]:
            if j in visited:
                continue
            visited.add(j)
            if j not in owners or augment(owners[j], visited):
                owners[j] = i
                return True
        return False

    for i in range(len(reference)):
        augment(i, set())
    matched = set(owners.values())
    short = {i for i, n in enumerate(reference) if n['endSeconds'] - n['startSeconds'] <= SHORT_SECONDS}
    tp = len(matched)
    return dict(truePositives=tp, referenceCount=len(reference), predictedCount=len(predicted),
                precision=tp / max(1, len(predicted)), recall=tp / max(1, len(reference)),
                f1=2 * tp / max(1, len(reference) + len(predicted)),
                shortReferenceCount=len(short), shortTruePositives=len(short & matched),
                shortRecall=len(short & matched) / max(1, len(short)), shortMaximumSeconds=SHORT_SECONDS,
                maximumOnsetErrorSeconds=max((abs(predicted[j]['startSeconds'] - reference[i]['startSeconds'])
                                             for j, i in owners.items()), default=0),
                reference=reference, predicted=predicted,
                missing=[n for i, n in enumerate(reference) if i not in matched],
                shortMissing=[n for i, n in enumerate(reference) if i in short - matched],
                extra=[n for j, n in enumerate(predicted) if j not in owners])


def summarize_rapid(rows, key='timbre'):
    summaries = {}
    for row in rows:
        sums = summaries.setdefault(row['corpus'][key], dict(truePositives=0, referenceCount=0,
                    predictedCount=0, shortReferenceCount=0, shortTruePositives=0))
        for name in sums:
            sums[name] += row[name]
    for sums in summaries.values():
        tp, ref, pred = (sums[k] for k in ('truePositives', 'referenceCount', 'predictedCount'))
        sums.update(precision=tp / max(1, pred), recall=tp / max(1, ref), f1=2 * tp / max(1, ref + pred),
                    shortRecall=sums['shortTruePositives'] / max(1, sums['shortReferenceCount']))
    return summaries
