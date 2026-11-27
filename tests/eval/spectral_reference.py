"""NumPy reference for the native spectral-chroma model at 22,050 Hz."""
import numpy as np

N = 8192
RATE = 22050
HOP = 2048
SHAPES = (
    ("major", (0, 4, 7)), ("minor", (0, 3, 7)), ("diminished", (0, 3, 6)), ("augmented", (0, 4, 8)),
    ("sus2", (0, 2, 7)), ("sus4", (0, 5, 7)), ("power", (0, 7)), ("sixth", (0, 4, 7, 9)),
    ("minor6", (0, 3, 7, 9)), ("dominant7", (0, 4, 7, 10)), ("major7", (0, 4, 7, 11)),
    ("minor7", (0, 3, 7, 10)), ("half_diminished7", (0, 3, 6, 10)), ("diminished7", (0, 3, 6, 9)),
    ("minor_major7", (0, 3, 7, 11)), ("add9", (0, 2, 4, 7)), ("dominant9", (0, 2, 4, 7, 10)),
    ("major9", (0, 2, 4, 7, 11)), ("minor9", (0, 2, 3, 7, 10)),
)
N_CHORDS = len(SHAPES) * 12


def peaks(spectrum, start, stop, threshold, peak):
    bins = np.arange(start, stop)
    bins = bins[(spectrum[bins] >= peak * threshold) & (spectrum[bins] > spectrum[bins - 1])
                & (spectrum[bins] >= spectrum[bins + 1])]
    left, middle, right = np.log(np.maximum(1e-12, spectrum[bins[:, None] + [-1, 0, 1]])).T
    correction = np.clip(.5 * (left - right) / (left - 2*middle + right), -.5, .5)
    return (bins + correction) * RATE / N, spectrum[bins]


def tuning(audio):
    data = np.pad(audio, (0, N))
    window = np.hanning(N)
    vector = 0j
    for at in range(0, len(audio), 4096):
        spectrum = np.abs(np.fft.rfft(data[at:at+N] * window))
        hz, level = peaks(spectrum, int(np.ceil(90*N/RATE)), int(5000*N/RATE) + 1, .025, spectrum.max())
        pitch = 69 + 12*np.log2(hz/440)
        vector += np.sum(level**.75 * np.exp(2j*np.pi*pitch))
    return np.angle(vector) / (2*np.pi)


def frame_scores(audio):
    detune = tuning(audio)
    data = np.pad(audio, N//2)
    window = np.hanning(N+1)[:-1]
    lo, hi = int(np.ceil(44*N/RATE)), int(1600*N/RATE)
    masks = np.zeros((N_CHORDS, 12))
    for number, (_, intervals) in enumerate(SHAPES):
        for root in range(12):
            masks[number*12 + root, (root + np.array(intervals)) % 12] = 1
    lengths = masks.sum(axis=1)
    roots = np.arange(N_CHORDS) % 12
    scores = np.full((len(range(0, len(audio), HOP)), N_CHORDS+1), -3.)
    scores[:, -1] = 0.
    for i, at in enumerate(range(0, len(audio), HOP)):
        spectrum = np.abs(np.fft.rfft(data[at:at+N] * window))
        peak = spectrum[lo:hi].max()
        if peak <= .02:
            continue
        hz, level = peaks(spectrum, lo, hi, .04, peak)
        pitch = 69 + 12*np.log2(hz/440) - detune
        note = np.rint(pitch).astype("int32")
        weight = (level / peak)**.72 * np.maximum(0, 1-1.7*np.abs(pitch-note))
        chroma = np.bincount(note % 12, weight / np.sqrt(np.maximum(1, hz/240)), minlength=12)
        bass = np.bincount(note[hz < 330] % 12, (weight*(100/hz)**1.6)[hz < 330], minlength=12)
        if chroma.max() <= .1:
            continue
        chroma /= chroma.max()
        if bass.max():
            bass /= bass.max()
        present = masks @ chroma
        missing = masks @ np.maximum(0, .5-chroma)
        scores[i, :-1] = (.26*present - .47*(chroma.sum()-present) - 1.5*missing
                          + .43*bass[roots] + .12*chroma[roots] - .30*np.abs(lengths-3))
        scores[i, -1] = -.4
    return scores


def chord_labels(audio):
    emissions = frame_scores(audio)
    previous = np.zeros(N_CHORDS+1)
    back = np.empty(emissions.shape, dtype=np.int32)
    identity = np.arange(len(previous))
    for i, emission in enumerate(emissions):
        best = previous.argmax()
        keep = previous >= previous[best]-2.15
        back[i] = np.where(keep, identity, best)
        previous = emission + np.maximum(previous, previous[best]-2.15)
    label = previous.argmax()
    labels = [None] * len(back)
    for i in reversed(range(len(back))):
        if label != N_CHORDS:
            labels[i] = (label % 12, SHAPES[label//12][0])
        label = back[i, label]
    return labels
