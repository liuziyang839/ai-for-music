"""Validate the host's gain-consumption observations without Python clock mapping."""
import math
import statistics


def distribution(values):
    ordered = sorted(values)
    assert ordered and all(math.isfinite(v) and v >= 0 for v in ordered), values
    return {'count': len(ordered), 'min': ordered[0], 'median': statistics.median(ordered),
            'p95': ordered[math.ceil(.95 * len(ordered)) - 1], 'max': ordered[-1]}


def observations(capture, source, expected_values):
    rows = capture['updates']
    assert capture['clock'] == 'juce::Time::getHighResolutionTicks', capture
    assert capture['dropped'] == 0 and len(rows) == len(expected_values), capture
    assert [r['sequence'] for r in rows] == list(range(1, len(rows) + 1)), capture
    frequency = capture['ticksPerSecond']
    block_size = capture.get('blockSizeSamples', 480)
    for row, expected in zip(rows, expected_values):
        assert row['source'] == source and row['status'] == 'applied', ('Non-applied host update', row, capture)
        assert abs(row['value'] - expected) < 1e-5, (row, expected)
        assert row['appliedTicks'] >= row['ingressTicks'] > 0, row
        assert row['deviceBlockFrame'] >= 0 and 0 <= row['sampleOffset'] < block_size, row
        assert row['renderSamples'] > 0, row
        assert abs(row['latencyMs'] - (row['appliedTicks'] - row['ingressTicks']) * 1000 / frequency) < 1e-6, row
    return [row['latencyMs'] for row in rows]


def absolute_gate(values, sample_rate, block_size):
    assert math.isfinite(sample_rate) and sample_rate > 0 and block_size > 0
    result = distribution(values)
    block_ms = block_size * 1000 / sample_rate
    result.update(sampleRate=sample_rate, blockSizeSamples=block_size,
                  blockMilliseconds=block_ms, medianLimitMs=block_ms+1, p95LimitMs=2*block_ms)
    assert result['median'] <= result['medianLimitMs'], ('Internal median exceeds one block + 1 ms', result)
    assert result['p95'] <= result['p95LimitMs'], ('Internal p95 exceeds two blocks', result)
    return result


def compare(midi_values, fader_values):
    midi, fader = distribution(midi_values), distribution(fader_values)
    result = {'measurement': 'host ingress to first audio gain application',
              'midiDelayMs': midi, 'faderDelayMs': fader,
              'medianDifferenceMs': midi['median'] - fader['median'],
              'p95DifferenceMs': midi['p95'] - fader['p95'],
              'allowedMedianExtraMs': 1, 'allowedP95ExtraMs': 2}
    assert midi['median'] <= fader['median'] + 1, ('MIDI internal median exceeds fader + 1 ms', result)
    assert midi['p95'] <= fader['p95'] + 2, ('MIDI internal p95 exceeds fader + 2 ms', result)
    return result
