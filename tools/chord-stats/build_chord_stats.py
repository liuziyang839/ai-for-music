"""Build the non-commercial chord transition model from local corpus files."""
import argparse
from collections import Counter, defaultdict
import csv
from functools import lru_cache
import gzip
import json
from pathlib import Path
import re

QUALITIES = (
    "major", "minor", "diminished", "augmented", "sus2", "sus4", "power",
    "sixth", "minor6", "dominant7", "major7", "minor7", "half_diminished7",
    "diminished7", "minor_major7", "add9", "dominant9", "major9", "minor9",
)
QUALITY_ID = {name: i for i, name in enumerate(QUALITIES)}
RADIX = 12 * len(QUALITIES)
NOTES = dict(zip("CDEFGAB", (0, 2, 4, 5, 7, 9, 11)))
NOTE = re.compile(r"([A-G])((?:s(?!us)|[#b♯♭-]){0,2})(.*)")
EXACT = {
    "": "major", "maj": "major", "^": "major", "m": "minor",
    "dim": "diminished", "o": "diminished", "0": "diminished", "°": "diminished",
    "aug": "augmented", "+": "augmented", "sus2": "sus2", "sus4": "sus4",
    "5": "power", "6": "sixth", "m6": "minor6", "7": "dominant7",
    "maj7": "major7", "^7": "major7", "m7": "minor7",
    "m7b5": "half_diminished7", "ø": "half_diminished7", "ø7": "half_diminished7",
    "%7": "half_diminished7", "dim7": "diminished7", "o7": "diminished7",
    "07": "diminished7", "°7": "diminished7", "mmaj7": "minor_major7",
    "m^7": "minor_major7", "add9": "add9", "9": "dominant9",
    "maj9": "major9", "^9": "major9", "m9": "minor9",
}
# Report lossy mappings separately from equivalent spellings.
FOLDS = (
    (r"(?:[679]|11|13|maj7)?(?:b9)?sus2", "sus2", "带扩展音的 sus2"),
    (r"(?:[679]|11|13|maj7)?(?:b9|b13)?sus4?", "sus4", "sus / 带扩展音的 sus4"),
    (r"no3d|no3", "power", "省略三音"),
    (r"mmaj(?:9|11|13)", "minor_major7", "小大九／十一／十三"),
    (r"maj(?:9|11|13)(?:[#bs][0-9]+|11s)*|majs9(?:11s)?", "major9", "大九变音／大十一／大十三"),
    (r"maj7(?:[#b][0-9]+)+", "major7", "大七加变音"),
    (r"m(?:9|11|13)(?:[#b][0-9]+|13b)*|m7b9", "minor9", "小九变音／小十一／小十三"),
    (r"madd(?:9|11|13)|mb6|m69|maug|mb9", "minor", "小三和弦加音或变音"),
    (r"add(?:11|13)", "add9", "大三和弦加十一／十三"),
    (r"69|6/9", "sixth", "大六加九"),
    (r"augmaj(?:7|9|11)", "augmented", "增三和弦加大七或扩展音"),
    (r"dim(?:b7|b9|9|11b?9?|13b9|add(?:11|13))", "diminished", "减三和弦加音或变音"),
    (r"7(?:alt|(?:[#b](?:5|9|11|13))+)", "dominant7", "属七变音／7alt"),
    (r"(?:9|11|13)(?:[#b](?:5|9|11|13)|s|b)*", "dominant9", "属九变音／属十一／属十三"),
)
FOLDS = tuple((re.compile(pattern), quality, label) for pattern, quality, label in FOLDS)
MINOR_QUALITIES = {"minor", "minor6", "minor7", "minor9", "minor_major7"}
FAMILIES = {
    "pop": ("pop", "ballad", "cantopop", "jpop", "city_pop", "kpop", "synthpop", "indie_pop"),
    "rock": ("rock", "art_rock", "alt_rock", "britpop", "shoegaze", "post_rock", "punk", "metal"),
    "soul": ("soul", "funk_disco", "rnb", "neosoul", "gospel"),
    "jazz": ("jazz", "swing", "ballad_jazz", "waltz", "jazz_fusion", "smooth_jazz", "modal_jazz"),
    "electronic": ("house", "edm", "lofi", "ambient"),
    "hiphop": ("trap", "boom_bap", "east_coast", "west_coast"),
    "roots": ("folk", "country", "bluegrass", "blues"),
    "world": ("bossa", "salsa", "reggae", "reggaeton"),
    "screen": ("film", "game", "anime_score", "ambient_score"),
    "classical": ("classical", "baroque", "classicism", "romantic", "impressionism"),
}
BUCKETS = tuple(bucket for buckets in FAMILIES.values() for bucket in buckets)
MIN_COUNTS = (3, 5, 8)
TOP_NEXT = (10, 8, 6)
TOP_CONTEXTS = (144, 112, 72)
REQUIRED_BYTES = 400_000
TOTAL_BYTES = 4_000_000
CORPUS_MIN_SONGS = 300
RULES_ONLY = {"classical"}  # Preserve the original corpus-free general preset.
KEY_PROFILES = (
    (6, -4, 2, -3, 3, 3, -4, 4, -3, 2, -2, 1),
    (6, -4, 1, 3, -4, 3, -4, 4, 2, -3, 2, 0),
)
RESTS = {"", "n", "nc", "n.c.", "x", "%", "-"}


def read_note(text):
    match = NOTE.fullmatch(text)
    if not match:
        return None
    root, accidental, suffix = match.groups()
    pitch = NOTES[root] + sum(1 if char in "#♯s" else -1 for char in accidental)
    return pitch % 12, suffix


@lru_cache(maxsize=8192)
def parse_chord(symbol, source):
    """Return (root, quality ID, bass, lossy mapping index) or None."""
    stem = symbol.strip().replace("−", "-")
    # Inline alternatives occur in JazzStandards; only the main annotation sounds.
    stem = stem.split("(", 1)[0].strip()
    root_text, slash, bass_text = stem.partition("/")
    if root_text.endswith("6") and (bass_text == "9" or bass_text.startswith("9/")):
        root_text += "/9"
        _, slash, bass_text = bass_text.partition("/")
    stem = root_text
    if not stem:
        return None
    # In iReal notation '-' as a quality represents minor; JHT uses it in flat keys.
    if source != "jht":
        stem = re.sub(r"^([A-G][#b♯♭]?)-", r"\1m", stem)
    note = read_note(stem)
    if not note:
        return None
    root, suffix = note
    suffix = re.sub(r"^(m?)M(?=\d|$)", r"\1maj", suffix)
    suffix = suffix.lower().replace("min", "m").replace("♯", "#").replace("♭", "b")
    if suffix not in EXACT:
        for index, (pattern, quality, _) in enumerate(FOLDS):
            if pattern.fullmatch(suffix):
                break
        else:
            return None
    else:
        quality, index = EXACT[suffix], None
    bass = read_note(bass_text) if slash else None
    if slash and (bass is None or bass[1]):
        return None
    return root, QUALITY_ID[quality], bass[0] if bass else None, index


def parse_key(text, source):
    if not isinstance(text, str) or not text.strip():
        return None
    text = text.strip()
    note = read_note(text[0].upper() + text[1:])
    if not note:
        return None
    root, suffix = note
    suffix = suffix.lower()
    if suffix not in ("", "maj", "major", "m", "min", "minor"):
        return None
    return root, "minor" if suffix in ("m", "min", "minor") or (source == "jht" and text[0].islower()) else "major"


def estimate_key(sections):
    """Fit a root profile, with tonic quality, phrase endpoints and V–I evidence."""
    votes = [0] * 12
    tonics = [[0] * 12 for _ in KEY_PROFILES]
    for section in sections:
        for position, (root, quality) in enumerate(section):
            name = QUALITIES[quality]
            votes[root] += 1
            if name in ("diminished", "half_diminished7", "diminished7", "augmented", "dominant7", "dominant9", "power"):
                continue
            mode = int(name in MINOR_QUALITIES)
            tonics[mode][root] += 2 + (position == 0) + 4 * (position == len(section) - 1)
            if position and (section[position - 1][0] - root) % 12 == 7:
                tonics[mode][root] += 3
    sparse = [(root, count) for root, count in enumerate(votes) if count]
    end = sections[-1][-1][0]
    mode, tonic = max(
        ((mode, root) for mode in range(2) for root, _ in sparse),
        key=lambda pair: (
            sum(KEY_PROFILES[pair[0]][(root - pair[1]) % 12] * count for root, count in sparse)
            + tonics[pair[0]][pair[1]], -((pair[1] - end) % 12)
        ),
    )
    return tonic, ("major", "minor")[mode]


# Anchored against individual Spotify tags. A qualifier such as "instrumental"
# can retain its subgenre; unrelated phrases such as "baroque pop" stay separate.
TAGS = {
    "ballad": r"(?:(?:classic |singaporean |malaysian )?mandopop|c-pop|mainland chinese pop|taiwan(?:ese)? pop|chinese pop|ballads?|acoustic pop|piano rock|soft rock)",
    "cantopop": r"(?:classic )?cantopop|cantonese pop",
    "jpop": r"j-pop(?: .+)?|anime|anime rock|anime cv|j-rock",
    "city_pop": r"(?:classic |indonesian |pinoy |korean |japanese )?city pop",
    "kpop": r"k-pop(?: .+)?",
    "synthpop": r"(?:.+ )?synthpop|synth pop|(?:.+ )?new wave",
    "indie_pop": r"(?:.+ )?indie pop|bedroom pop",
    "art_rock": r"(?:.+ )?(?:art rock|progressive rock)",
    "alt_rock": r"(?:.+ )?(?:alternative rock|indie rock|(?:post-)?grunge)",
    "britpop": r"(?:.+ )?britpop",
    "shoegaze": r"(?:.+ )?(?:shoegaze|dream pop)",
    "post_rock": r"(?:.+ )?(?:post-rock|math rock)(?: latinoamericano)?",
    "punk": r"(?:.+ )?(?:punk|punk rock|emo)|emocore",
    "metal": r"(?:.+ )?metal",
    "soul": r"motown|classic soul|southern soul|deep soul|soul",
    "funk_disco": r"funk|disco|classic funk rock|post-disco|(?:.+ )disco funk",
    "rnb": r"(?:.+ )?(?:contemporary r&b|r&b|neo[- ]?soul)",
    "neosoul": r"neo[- ]?soul(?:-jazz)?",
    "gospel": r"(?:.+ )?gospel",
    "swing": r"(?:bebop|hard bop|swing jazz)",
    "bossa": r"(?:bossa nova|latin jazz|samba jazz)",
    "jazz_fusion": r"(?:.+ )?jazz fusion|fusion jazz",
    "smooth_jazz": r"(?:.+ )?smooth jazz",
    "modal_jazz": r"modal jazz|spiritual jazz|post-bop",
    "house": r"(?:disco |deep |electro |progressive |chicago |filter |french |soulful )?house",
    "edm": r"edm|future bass|brostep|melodic dubstep",
    "lofi": r"lo-fi|lo-fi beats|lo-fi chill|(?:.+ )?chillhop",
    "ambient": r"(?:dark |ambient )?ambient|downtempo|trip hop",
    "trap": r"(?:.+ )?trap",
    "boom_bap": r"(?:.+ )?jazz rap|(?:.+ )?boom bap(?: .+)?|jazz hip hop",
    "east_coast": r"east coast hip hop|hardcore hip hop|new york hip hop|queens hip hop",
    "west_coast": r"west coast rap|g[ -]funk|cali rap|gangster rap",
    "folk": r"(?:.+ )?folk|folk rock",
    "country": r"(?:classic |contemporary |outlaw |traditional |alternative )?country",
    "bluegrass": r"(?:.+ )?bluegrass",
    "blues": r"(?:.+ )?blues|blues rock",
    "salsa": r"(?:.+ )?salsa(?: .+)?",
    "reggae": r"(?:.+ )?reggae|roots reggae|dub",
    "reggaeton": r"(?:.+ )?reggaeton",
    "film": r"soundtrack|film score|cinematic|epicore|hollywood|orchestral soundtrack",
    "game": r"video game music|(?:.+ )?vgm|vgm remix|(?:indie )?game soundtrack|touhou",
    "anime_score": r"anime score|japanese soundtrack|anime piano|anime soundtrack|classic anime",
    "ambient_score": r"ambient soundtrack|(?:.+ )?soundtrack ambient|ambient score|cinematic ambient|dark ambient",
    "classical": r"classical",
    "baroque": r"(?:.+ )?baroque",
    "classicism": r"classical era|viennese classical",
    "romantic": r"(?:(?:early |late )?romantic era|post-romantic era)",
    "impressionism": r"impressionism|(?:early )?modern classical",
}
TAG_RULES = tuple((bucket, re.compile(pattern)) for bucket, pattern in TAGS.items())
TAG_TEXT = re.compile(r"'(.*?)'(?:\s|$)")
MAIN_BUCKETS = {
    "pop": ("pop",), "pop rock": ("pop", "rock"), "rock": ("rock",),
    "punk": ("rock", "punk"), "metal": ("rock", "metal"),
    "soul": ("rnb",), "jazz": ("jazz",), "country": ("country",), "reggae": ("reggae",),
}


@lru_cache(maxsize=8192)
def tag_buckets(tag):
    return tuple(bucket for bucket, pattern in TAG_RULES if pattern.fullmatch(tag))


def chordonomicon_buckets(main, tags, rock_genre=""):
    tags = {*TAG_TEXT.findall(tags.lower()), rock_genre.strip().lower()}
    buckets = set(MAIN_BUCKETS.get(main, ()))
    for tag in tags:
        buckets.update(tag_buckets(tag))
    if (main == "alternative" and any("rock" in tag for tag in tags)
            or {"classic rock", "album rock", "psychedelic rock"} & tags):
        buckets.add("rock")
    if {"soul", "neosoul"} & buckets:
        buckets.add("rnb")
    if {"swing", "bossa", "modal_jazz", "jazz_fusion", "smooth_jazz"} & buckets:
        buckets.add("jazz")
    return sorted(buckets)


def chordonomicon(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for row in csv.DictReader(stream):
            buckets = chordonomicon_buckets(row["main_genre"], row["genres"], row["rock_genre"])
            yield buckets, None, [row["chords"].split()] if buckets else ()


def jazzstandards(path):
    for song in json.loads(path.read_text(encoding="utf-8-sig")):
        rhythm = song.get("Rhythm", "").lower()
        buckets = ["jazz"]
        for bucket, pattern in (
            ("swing", r"swing"), ("bossa", r"bossa|latin|samba"),
            ("ballad_jazz", r"ballad"), ("waltz", r"waltz"),
        ):
            if re.search(pattern, rhythm):
                buckets.append(bucket)
        sections = []
        for section in song["Sections"]:
            main = section["MainSegment"]["Chords"]
            endings = [ending["Chords"] for ending in section.get("Endings", [])]
            # Count the main section once; alternative endings are separate phrases.
            sections.extend(re.split(r"[|,]", ending) for ending in endings[:-1])
            sections.append(re.split(r"[|,]", "|".join([main, *endings[-1:]])))
        yield buckets, parse_key(song.get("Key"), "jazzstandards"), sections


def jht(path):
    for song in json.loads(path.read_text(encoding="utf-8-sig")):
        meter = song.get("meter") or {}
        buckets = ("jazz", "waltz") if (meter.get("numerator"), meter.get("denominator")) == (3, 4) else ("jazz",)
        yield buckets, parse_key(song.get("key"), "jht"), [song["chords"]]


PITCH_NAMES = ("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")
DEGREES = ("I", "II", "III", "IV", "V", "VI", "VII")
SCALES = {"major": (0, 2, 4, 5, 7, 9, 11), "minor": (0, 2, 3, 5, 7, 8, 10)}
POP909_TYPES = {
    "maj6": "6", "hdim7": "m7b5", "maj(2)": "add9", "maj(9)": "add9",
    "maj(4)": "add11", "maj(11)": "add11", "maj7(2)": "maj9", "maj7(9)": "maj9",
    "maj6(2)": "6/9", "maj6(9)": "6/9", "min(2)": "madd9", "min(9)": "madd9",
    "min(11)": "madd11", "min(6)": "m6", "min7(4)": "m11", "min7(11)": "m11",
    "min7(13)": "m13", "maj9(13)": "maj13", "9(13)": "13", "7(4)": "7sus4",
    "sus4(b7)": "7sus4", "sus4(b7,9)": "9sus4", "sus4(b7,9,13)": "13sus4", "sus4(9)": "9sus4",
}
DCML_TYPES = {
    "M": "", "m": "m", "o": "dim", "+": "aug", "Mm7": "7", "MM7": "maj7",
    "mm7": "m7", "%7": "m7b5", "o7": "dim7", "mM7": "mmaj7",
}
DCML_SOURCES = {
    "dcml-corelli": "baroque",
    "dcml-beethoven_piano_sonatas": "classicism",
    "dcml-grieg_lyric_pieces": "romantic",
    "dcml-schumann_kinderszenen": "romantic",
    "dcml-liszt_pelerinage": "romantic",
    "dcml-ABC": "classicism",
    "dcml-mozart_piano_sonatas": "classicism",
    "dcml-chopin_mazurkas": "romantic",
    "dcml-dvorak_silhouettes": "romantic",
    "dcml-debussy_suite_bergamasque": "impressionism",
}


def timed_labels(path):
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        if line.strip():
            start, end, label = line.split(maxsplit=2)
            yield float(start), float(end), label


def pop909_symbol(label):
    root, colon, rest = label.partition(":")
    if not colon:
        return label
    quality, slash, bass_degree = rest.partition("/")
    quality = POP909_TYPES.get(quality, quality.partition("(")[0])
    # Harte notation puts the bass interval after the slash, not a pitch name.
    root_note = read_note(root)
    if root_note is None:
        return label
    if not slash:
        return root + quality
    match = re.fullmatch(r"([b#]*)([1-7])", bass_degree)
    if not match:
        return label
    accidental, degree = match.groups()
    bass = root_note[0] + SCALES["major"][int(degree) - 1] + accidental.count("#") - accidental.count("b")
    return root + quality + "/" + PITCH_NAMES[bass % 12]


def pop909(path):
    for chord_file in sorted(path.glob("*/chord_audio.txt")):
        sections = [[]]
        tonic_durations = Counter()
        changes = []
        for start, end, label in timed_labels(chord_file.with_name("key_audio.txt")):
            key = parse_key(label.replace(":", ""), "pop909")
            if key is not None:
                tonic_durations[key] += end - start
                changes.append(start)
        boundaries = iter(sorted(changes))
        boundary = next(boundaries, float("inf"))
        for start, end, label in timed_labels(chord_file):
            while boundary < end:
                if sections[-1]:
                    sections.append([])
                boundary = next(boundaries, float("inf"))
            # Use the audio annotations and the longest-duration annotated key for the song.
            sections[-1].append(pop909_symbol(label))
        key = tonic_durations.most_common(1)[0][0] if tonic_durations else None
        yield ("ballad",), key, sections


def dcml_local_root(global_key, local_key):
    root, mode = global_key
    for degree in reversed(local_key.split("/")):
        match = re.fullmatch(r"([b#]*)([ivIV]+)", degree)
        if not match or match[2].upper() not in DEGREES:
            return None
        accidental, numeral = match.groups()
        root += SCALES[mode][DEGREES.index(numeral.upper())] + accidental.count("#") - accidental.count("b")
        mode = "major" if numeral.isupper() else "minor"
    return root % 12


def dcml(path, bucket):
    for motion in sorted(path.glob("*.harmonies.tsv")):
        sections = [[]]
        key = None
        previous_mc = 0
        with motion.open(encoding="utf-8-sig", newline="") as stream:
            for row in csv.DictReader(stream, delimiter="\t"):
                chord = row["chord"]
                if not chord:
                    continue
                if key is None:
                    key = parse_key(row["globalkey"], "jht")
                # Count local tonicizations in absolute pitches, retaining the movement's global key.
                if key is None:
                    continue
                row_key = parse_key(row["globalkey"], "jht")
                local_root = dcml_local_root(row_key, row["localkey"]) if row_key else None
                suffix = DCML_TYPES.get(row["chord_type"])
                mc = int(row["mc"])
                if mc < previous_mc and sections[-1]:
                    sections.append([])
                previous_mc = mc
                if chord == "@none":
                    symbol = "N"
                elif local_root is None or suffix is None or not row["root"]:
                    symbol = "?"
                else:
                    # DCML root and bass are fifth offsets from the local tonic.
                    root = (local_root + 7 * int(row["root"])) % 12
                    symbol = PITCH_NAMES[root] + suffix
                    if row["bass_note"]:
                        bass = (local_root + 7 * int(row["bass_note"])) % 12
                        if bass != root:
                            symbol += "/" + PITCH_NAMES[bass]
                sections[-1].append(symbol)
        yield (bucket,), key, sections


def normalized_sections(raw_sections, source, audit):
    for raw in raw_sections:
        section = []
        for symbol in raw:
            symbol = symbol.strip()
            if not symbol or symbol.startswith("("):
                continue
            parsed = parse_chord(symbol, source)
            if parsed is None:
                if not symbol.startswith("<") and symbol.lower() not in RESTS:
                    audit["unknown"] += 1
                if section:
                    yield section
                    section = []
                continue
            root, quality, bass, fold = parsed
            audit["parsed"] += 1
            if fold is not None:
                audit[fold] += 1
            if bass is not None:
                audit["slash"] += 1
            # Inversions share harmonic function; keep root and quality in the model.
            chord = (root, quality)
            if not section or section[-1] != chord:
                section.append(chord)
        if section:
            yield section


def add_transitions(counts, tokens):
    # Integer encoding avoids allocating a tuple per n-gram in the large CSV.
    context = 0
    for position, token in enumerate(tokens):
        for order in range(min(position, 3)):
            counts[order][(context % POWERS[order]) * RADIX + token] += 1
        context = (context * RADIX + token) % POWERS[-1]


POWERS = tuple(RADIX ** order for order in (1, 2, 3))


def prune(counts, minimum, top_next, top_contexts):
    rows = defaultdict(list)
    for ngram, count in counts.items():
        if count >= minimum:
            context, token = divmod(ngram, RADIX)
            rows[context].append((token, count))
    ranked = sorted(rows, key=lambda context: (-sum(count for _, count in rows[context]), context))
    return {
        context: [number for pair in sorted(rows[context], key=lambda pair: (-pair[1], pair[0]))[:top_next] for number in pair]
        for context in sorted(ranked[:top_contexts])
    }


def collect(dataset_dir, include_supplements=True):
    counts = defaultdict(lambda: (Counter(), Counter(), Counter()))
    samples, audit, source_summary = Counter(), defaultdict(Counter), {}
    sources = {
        "chordonomicon": chordonomicon(dataset_dir / "chordonomicon/chordonomicon_v2.csv"),
        "jazzstandards": jazzstandards(dataset_dir / "jazzstandards/JazzStandards.json"),
        "jht": jht(dataset_dir / "jht/treebank.json"),
    }
    if include_supplements and (dataset_dir / "pop909").is_dir():
        sources["pop909"] = pop909(dataset_dir / "pop909")
    for name, bucket in DCML_SOURCES.items():
        if include_supplements and (dataset_dir / name).is_dir():
            sources[name] = dcml(dataset_dir / name, bucket)
    for name, songs in sources.items():
        read, used, inferred = 0, 0, 0
        for buckets, key, raw in songs:
            read += 1
            if not buckets:
                continue
            sections = list(normalized_sections(raw, name, audit[name]))
            if not any(len(section) >= 2 for section in sections):
                continue
            used += 1
            if key is None:
                key = estimate_key(sections)
                inferred += 1
            tonic, mode = key
            song_counts = (Counter(), Counter(), Counter())
            token_count = 0
            for section in sections:
                tokens = [((root - tonic) % 12) * len(QUALITIES) + quality for root, quality in section]
                token_count += len(tokens)
                add_transitions(song_counts, tokens)
            for bucket in buckets:
                bucket_mode = f"{bucket}:{mode}"
                samples[bucket_mode, "songs"] += 1
                samples[bucket, name] += 1
                samples[bucket_mode, "tokens"] += token_count
                for total, local in zip(counts[bucket_mode], song_counts):
                    total.update(local)
        source_summary[name] = (read, used, inferred)
    return counts, samples, audit, source_summary


def compact(value):
    return json.dumps(value, separators=(",", ":"), ensure_ascii=True)


def build(dataset_dir, output, report, include_supplements=True):
    counts, samples, audit, source_summary = collect(dataset_dir, include_supplements)
    tables = {
        key: [prune(counter, minimum, top, contexts) for counter, minimum, top, contexts
              in zip(value, MIN_COUNTS, TOP_NEXT, TOP_CONTEXTS)]
        for key, value in sorted(counts.items()) if key.split(":")[0] not in RULES_ONLY
    }
    coverage = {}
    outputs = {}
    for family, buckets in FAMILIES.items():
        packed = {}
        for bucket in buckets:
            for mode in ("major", "minor"):
                key = f"{bucket}:{mode}"
                if any(tables.get(key, [])):
                    packed[key] = compact(tables[key])
            if any(f"{bucket}:{mode}" in packed for mode in ("major", "minor")):
                coverage[bucket] = sum(samples[bucket, name] for name in source_summary) >= CORPUS_MIN_SONGS
        lines = [
            "// Generated by tools/chord-stats/build_chord_stats.py.",
            "// CC BY-NC-SA 4.0 aggregate corpus statistics. See docs/chord-stats.md.",
            "export const chordStatTables: Readonly<Record<string, string>> = {",
            *(f"  {compact(key)}: {compact(value)}," for key, value in packed.items()),
            "};",
            "",
        ]
        outputs[f"chordStats.{family}.ts"] = "\n".join(lines).encode("utf-8")
    outputs["chordStats.coverage.ts"] = (
        "// Generated by tools/chord-stats/build_chord_stats.py. No transition tables.\n"
        f"export const chordStatQualities = {compact(QUALITIES)} as const;\n"
        "export const chordStatCoverage: Readonly<Partial<Record<string, boolean>>> = {\n"
        + "".join(f"  {compact(bucket)}: {compact(value)},\n" for bucket, value in coverage.items())
        + "};\n"
    ).encode("utf-8")
    total_size = sum(map(len, outputs.values()))
    for filename, data in outputs.items():
        if len(data) > REQUIRED_BYTES:
            raise ValueError(f"{filename} is {len(data):,} bytes, exceeding {REQUIRED_BYTES:,}")
    if total_size > TOTAL_BYTES:
        raise ValueError(f"Total size {total_size:,} exceeds {TOTAL_BYTES:,} bytes")

    output.mkdir(parents=True, exist_ok=True)
    report.parent.mkdir(parents=True, exist_ok=True)
    for filename, data in outputs.items():
        (output / filename).write_bytes(data)
    report.write_text(statistics(samples, audit, source_summary, tables, outputs, coverage),
                      encoding="utf-8", newline="\n")


def statistics(samples, audit, source_summary, tables, outputs, coverage):
    lines = [
        "| 文件 | 原始字节 | gzip 字节 |",
        "| --- | ---: | ---: |",
        *(f"| {name} | {len(data):,} | {len(gzip.compress(data, mtime=0)):,} |" for name, data in outputs.items()),
        f"| 合计 | {sum(map(len, outputs.values())):,} | {sum(len(gzip.compress(data, mtime=0)) for data in outputs.values()):,} |",
        "",
        "| 来源 | 读取曲目 | 纳入统计 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for source, (read, used, inferred) in source_summary.items():
        counts = audit[source]
        lines.append(f"| {source} | {read:,} | {used:,} | {inferred:,} | {counts['parsed']:,} | {counts['unknown']:,} | {counts['slash']:,} |")
    lines += [
        "",
        "| 桶 | 大调曲目 | 小调曲目 | 大调 token | 小调 token | 词表 token | 保留转移 | 来源及样本数 | 规则为主 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |",
    ]
    for bucket in BUCKETS:
        modes = [f"{bucket}:{mode}" for mode in ("major", "minor")]
        song_counts = [samples[mode, "songs"] for mode in modes]
        tokens = [samples[mode, "tokens"] for mode in modes]
        rows = [row for mode in modes for table in tables.get(mode, []) for row in table.values()]
        vocabulary = set()
        for mode in modes:
            for order, table in enumerate(tables.get(mode, []), start=1):
                for context, row in table.items():
                    vocabulary.update(row[::2])
                    for _ in range(order):
                        context, token = divmod(context, RADIX)
                        vocabulary.add(token)
        retained = sum(len(row) // 2 for row in rows)
        sources = "、".join(f"{source} {samples[bucket, source]:,}" for source in source_summary
                           if samples[bucket, source]) or "—"
        numbers = " | ".join(f"{n:,}" for n in [*song_counts, *tokens, len(vocabulary), retained])
        lines.append(f"| {bucket} | {numbers} | {sources} | {'否' if coverage.get(bucket) else '是'} |")
    parsed = sum(counts["parsed"] for counts in audit.values())
    lines += [
        "", "占比以所有来源已解析的和弦符号总数为分母。等价写法不计入有损归并。", "",
        "| 符号族 | 归并到 | 次数 | 占比 |",
        "| --- | --- | ---: | ---: |",
    ]
    for index, (_, quality, label) in enumerate(FOLDS):
        n = sum(counts[index] for counts in audit.values())
        lines.append(f"| {label} | `{quality}` | {n:,} | {n / max(1, parsed):.4%} |")
    folds = sum(counts[index] for counts in audit.values() for index in range(len(FOLDS)))
    lines.append(f"| 合计 | | {folds:,} | {folds / max(1, parsed):.4%} |")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--datasets", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=Path("ui/src/lib"), help="Directory for generated family modules")
    parser.add_argument("--report", type=Path, required=True, help="Markdown statistics fragment")
    parser.add_argument("--base-only", action="store_true", help="Use only the three original corpora")
    args = parser.parse_args()
    build(args.datasets, args.output, args.report, not args.base_only)


if __name__ == "__main__":
    main()
