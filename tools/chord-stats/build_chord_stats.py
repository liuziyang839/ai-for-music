"""Build the non-commercial chord transition model from local corpus files."""
import argparse
from collections import Counter, defaultdict
import csv
from difflib import SequenceMatcher
from functools import lru_cache
import gzip
from io import TextIOWrapper
from itertools import groupby
import json
from pathlib import Path
import re
from typing import NamedTuple
import unicodedata
from urllib.parse import unquote
from zipfile import ZipFile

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


def jazzstandards(path, with_identity=False):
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
        record = (buckets, parse_key(song.get("Key"), "jazzstandards"), sections)
        yield Track(*record, song.get("Title", ""), (song.get("Composer", ""),)) if with_identity else record


def jht(path, with_identity=False):
    for song in json.loads(path.read_text(encoding="utf-8-sig")):
        meter = song.get("meter") or {}
        buckets = ("jazz", "waltz") if (meter.get("numerator"), meter.get("denominator")) == (3, 4) else ("jazz",)
        record = (buckets, parse_key(song.get("key"), "jht"), [song["chords"]])
        yield Track(*record, song.get("title", ""), (song.get("composers", ""),)) if with_identity else record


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


def dcml_sections(rows):
    sections = [[]]
    key = None
    previous_mc = 0
    for row in rows:
        chord = row["chord"]
        if not chord:
            continue
        row_key = parse_key(row["globalkey"], "jht")
        key = key or row_key
        # Count local tonicizations in absolute pitches, retaining the movement's global key.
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
    return key, sections


def dcml(path, bucket):
    for motion in sorted(path.glob("*.harmonies.tsv")):
        with motion.open(encoding="utf-8-sig", newline="") as stream:
            key, sections = dcml_sections(csv.DictReader(stream, delimiter="\t"))
        yield (bucket,), key, sections


def tonal_piano(path, existing):
    with ZipFile(path) as archive, archive.open("dcml_corpora.expanded.tsv") as raw:
        rows = csv.DictReader(TextIOWrapper(raw, encoding="utf-8"), delimiter="\t")
        for (corpus, piece), group in groupby(rows, key=lambda row: (row["corpus"], row["piece"])):
            source = "dcml-" + corpus
            bucket = DCML_SOURCES.get(source, "romantic")
            duplicate = source if piece in existing.get(source, ()) else ""
            key, sections = dcml_sections(group)
            yield f"tonal-piano/{corpus}", Track(("classical", bucket), key, sections, piece, (), duplicate)


class Track(NamedTuple):
    buckets: tuple
    key: tuple | None
    sections: list
    title: str
    credits: tuple
    known_duplicate: str = ""


def identity_text(text):
    text = unicodedata.normalize("NFKD", unquote(text).casefold())
    text = "".join(char for char in text if not unicodedata.combining(char))
    return re.sub(r"[^\w]+", " ", text.replace("’", "").replace("'", "")).strip()


def title_key(title):
    if not isinstance(title, str):
        return ""
    title = re.sub(r"\s*[\[(](?:feat\.? |live\b|remaster\b|radio edit\b)[^\])]*[\])]$", "", title, flags=re.I)
    return identity_text(title).replace(" ", "")


def credit_keys(credits):
    for credit in credits:
        if isinstance(credit, (list, tuple)):
            yield from credit_keys(credit)
            continue
        if not isinstance(credit, str):
            continue
        for person in re.split(r"\s*[;&]\s*|\band\b", credit, flags=re.I):
            name = identity_text(person)
            if name and name not in {"traditional", "trad", "unknown", "anonymous", "various", "n a"}:
                key = "".join(sorted(name.split()))
                yield "bachjohannsebastian" if key in ("bach", "bachjs") else key


class SongIndex:
    """Require matching credits before allowing small differences in titles."""
    def __init__(self):
        self.titles = defaultdict(dict)

    def find(self, track):
        title = title_key(track.title)
        if not title:
            return None
        for credit in credit_keys(track.credits):
            titles = self.titles.get(credit, {})
            if title in titles:
                return titles[title]
            if len(title) >= 10:
                for candidate, source in titles.items():
                    if (abs(len(title) - len(candidate)) <= 2 and title[:2] == candidate[:2]
                            and re.findall(r"\d+", title) == re.findall(r"\d+", candidate)
                            and SequenceMatcher(None, title, candidate, autojunk=False).ratio() >= .92):
                        return source
        return None

    def add(self, track, source):
        title = title_key(track.title)
        if title:
            for credit in credit_keys(track.credits):
                self.titles[credit].setdefault(title, source)


def parse_jams_key(label):
    label = label.replace(":", " ").strip()
    label = re.sub(r"\s+(minor|major)or$", r" \1", label, flags=re.I)
    return parse_key(label.replace(" ", ""), "jams" if " " in label else "jht")


def roman_symbol(label):
    """Read ChoCo's key-prefixed Roman numerals, including figured-bass inversions."""
    if label in ("N", "X"):
        return label
    key_text, colon, numeral = label.partition(":")
    key = parse_jams_key(key_text) if colon else None
    if key is None:
        return "?"
    chord, slash, applied = numeral.replace("♭", "b").replace("♯", "#").partition("/")
    if slash:
        root = dcml_local_root(key, applied)
        if root is None:
            return "?"
        key = root, "major" if applied.split("/")[0].isupper() else "minor"
    match = re.fullmatch(r"([b#]*)([ivIV]+)([o°ø+Mm]?)(64|65|43|42|2|6|7|9|11|13)?", chord)
    if not match or match[2].upper() not in DEGREES:
        return "?"
    accidental, degree, modifier, figure = match.groups()
    root = dcml_local_root(key, accidental + degree)
    seventh = figure in ("65", "43", "42", "2", "7", "9", "11", "13")
    if modifier in ("o", "°", "ø"):
        suffix = ("m7b5" if modifier == "ø" else "dim7") if seventh else "dim"
    elif modifier == "+":
        suffix = "aug"
    elif modifier == "M":
        suffix = "maj7" if seventh else ""
    elif degree.islower() or modifier == "m":
        suffix = "m9" if figure in ("9", "11", "13") else "m7" if seventh else "m"
    else:
        suffix = figure if figure in ("9", "11", "13") else "7" if seventh else ""
    steps = {"6": 1, "64": 2, "65": 1, "43": 2, "42": 3, "2": 3}
    intervals = {"m": (0, 3, 7), "m7": (0, 3, 7, 10), "m7b5": (0, 3, 6, 10),
                 "dim": (0, 3, 6), "dim7": (0, 3, 6, 9), "aug": (0, 4, 8, 10),
                 "maj7": (0, 4, 7, 11)}
    symbol = PITCH_NAMES[root] + suffix
    if figure in steps:
        bass = intervals.get(suffix, (0, 4, 7, 10))[steps[figure]]
        symbol += "/" + PITCH_NAMES[(root + bass) % 12]
    return symbol


def bcmh_track(text):
    """Read the published five-spine **harm files, keeping fermata boundaries."""
    title, composer, local_key, key = "", "", "", None
    sections = [[]]
    for line in text.splitlines():
        token = line.split("\t", 1)[0]
        if line.startswith("!!!OTL@@DE:"):
            title = line.split(":", 1)[1].strip()
        elif line.startswith("!!!COM:"):
            composer = line.split(":", 1)[1].strip()
        elif re.fullmatch(r"\*[A-Ga-g][#b-]?:", token):
            local_key = token[1:-1]
            key = key or parse_jams_key(local_key)
        elif token and token[0] not in "!*=.":
            if ":" in token:
                local_key, token = token.split(":", 1)
            numeral = token.rstrip(";")
            if numeral == "V(64)":
                numeral = "i64" if local_key[:1].islower() else "I64"
            sections[-1].append(roman_symbol(f"{local_key}:{numeral}"))
            if token.endswith(";"):
                sections.append([])
    return Track(("classical", "baroque"), key, sections, title, (composer,))


def bcmh(path):
    with ZipFile(path) as archive:
        for name in sorted(archive.namelist()):
            member = Path(name)
            if member.parent.name == "annotated" and member.suffix == ".krn":
                yield bcmh_track(archive.read(name).decode("utf-8-sig"))


def jams_chord(label):
    root, colon, suffix = label.partition(":")
    if colon and suffix.startswith("("):
        # Harte also permits an explicit interval list in place of a quality.
        intervals, _, bass = suffix.partition(")")
        degrees = set(intervals.lstrip("(").split(",")) - {"1"}
        ordered = ("b2", "2", "b3", "3", "4", "b5", "5", "#5", "6", "bb7", "b7", "7", "9")
        pitches = (1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 10, 11, 14)
        quality = pitch_set_quality(frozenset(p for d, p in zip(ordered, pitches) if d in degrees))
        if quality is None:
            return "?"
        suffix = quality + bass
    return pop909_symbol(root + colon + suffix) if colon else label


def jams_sections(document, prefer_roman=False):
    annotations = [a for a in document["annotations"] if a["data"]]
    by_kind = defaultdict(list)
    for annotation in annotations:
        by_kind[annotation["namespace"]].append(annotation["data"])
    keys = sorted((data for data in by_kind["key_mode"]), key=len)
    durations = Counter()
    for event in keys[0] if keys else ():
        key = parse_jams_key(event["value"])
        if key:
            durations[key] += event["duration"]
    key = durations.most_common(1)[0][0] if durations else None
    absolute = (by_kind["chord_harte"] or by_kind["chord"] or [[]])[0]
    roman = (by_kind["chord_roman"] or [[]])[0]
    if roman and (prefer_roman or not absolute):
        fallback = {event["time"]: jams_chord(event["value"]) for event in absolute}
        events = [(event, roman_symbol(event["value"])) for event in roman]
        events = [(event, fallback.get(event["time"], "?") if symbol == "?" else symbol)
                  for event, symbol in events]
    else:
        events = [(event, jams_chord(event["value"])) for event in absolute]
    boundaries = sorted({event["time"] for data in keys if len(data) > 1 for event in data[1:]}
                        | {event["time"] for data in by_kind["segment_open"] for event in data})
    markers = iter(boundaries)
    boundary = next(markers, float("inf"))
    sections = [[]]
    for event, symbol in events:
        while event["time"] >= boundary:
            if sections[-1]:
                sections.append([])
            boundary = next(markers, float("inf"))
        sections[-1].append(symbol)
    return key, sections


CHOCO_BUCKETS = {
    "biab-internet-corpus": ("pop",), "billboard": ("pop",), "casd": ("pop",),
    "isophonics": ("pop",), "jaah": ("jazz",), "jazz-corpus": ("jazz",),
    "nottingham": ("folk",), "real-book": ("jazz",), "robbie-williams": ("pop",),
    "rock-corpus": ("rock",), "rwc-pop": ("pop",), "uspop2002": ("pop",),
    "schubert-winterreise-score": ("classical", "romantic"),
    "schubert-winterreise-audio": ("classical", "romantic"),
    "mozart-piano-sonatas": ("classical", "classicism"),
    "weimar": ("jazz",), "when-in-rome": ("classical",), "wikifonia": ("pop",),
}
IREAL_BUCKETS = {
    "bossa nova": ("jazz", "bossa"), "samba": ("jazz", "bossa"),
    "latin": ("jazz",), "bolero": ("jazz",),
    "ballad": ("jazz", "ballad_jazz"), "waltz": ("jazz", "waltz"),
    "pop": ("pop",), "pop ballad": ("pop",), "rock": ("rock",),
    "rock pop": ("rock", "pop"), "rock ballad": ("rock",),
    "folk rock": ("folk", "rock"), "soul": ("soul",), "funk": ("funk_disco",),
    "rnb": ("rnb",), "country": ("country",), "country ballad": ("country",),
}
MODAL_TUNES = {
    ("sowhat", "davismiles"), ("sowhat", "coltranejohn"), ("milestones", "davismiles"),
    ("milestonesnew", "davismiles"), ("passiondance", "mccoytyner"),
    ("littlesunflower", "freddiehubbard"),
    ("maidenvoyage", "hancockherbie"), ("impressions", "coltranejohn"),
    ("footprints", "shorterwayne"), ("footprints", "shorter"),
    ("myfavoritethings", "coltranejohn"),
}


def choco_track(partition, document, dcml_existing):
    meta, labels = document["file_metadata"], document["sandbox"]
    title = meta.get("title", "").strip()
    composers = tuple(labels.get("composers") or ())
    performers = tuple(labels.get("performers") or ())
    credits = (meta.get("artist", ""), *composers, *performers)
    genre = labels.get("genre", "").strip().lower()
    buckets = list(CHOCO_BUCKETS.get(partition, ()))
    duplicate = ""
    if partition == "ireal-pro":
        buckets = list(IREAL_BUCKETS.get(genre, ("jazz",)))
        if "swing" in genre:
            buckets.append("swing")
        if "blues" in genre:
            buckets = ["blues", "jazz"]
    if partition == "when-in-rome":
        names = " ".join(composers).lower()
        collection = str(labels.get("collection") or "").lower()
        if any(name in names for name in ("bach", "monteverdi", "handel", "purcell")):
            buckets.append("baroque")
        elif any(name in names for name in ("haydn", "mozart", "beethoven")):
            buckets.append("classicism")
        else:
            buckets.append("romantic")
        if "beethoven" in names:
            quartet = re.search(r"\bQuartet No\. (\d+)", title, flags=re.I)
            movement = str(labels.get("movement") or "")
            if quartet and movement.isdecimal() and any(
                piece.startswith(f"n{int(quartet[1]):02d}op") and piece.endswith(f"_{int(movement):02d}")
                for piece in dcml_existing.get("dcml-ABC", ())
            ):
                duplicate = "dcml-ABC"
            sonata = re.search(r"\bPiano Sonata (\d+)", title, flags=re.I)
            if sonata and movement.isdecimal():
                piece = f"{int(sonata[1]):02d}-{int(movement)}"
                if piece in dcml_existing.get("dcml-beethoven_piano_sonatas", ()):
                    duplicate = "dcml-beethoven_piano_sonatas"
        if "schumann" in names and "kinderszenen" in collection and dcml_existing.get("dcml-schumann_kinderszenen"):
            duplicate = "dcml-schumann_kinderszenen"
        # Reused movement titles such as Allegro need their work/number context.
        title = " ".join((title, collection, str(labels.get("movement") or ""))).strip()
    if partition == "mozart-piano-sonatas":
        if len(dcml_existing.get("dcml-mozart_piano_sonatas", ())) == 54:
            duplicate = "dcml-mozart_piano_sonatas"
        title += " movement " + str(labels.get("movement_no"))
    if partition in ("weimar", "ireal-pro", "jaah"):
        if any((title_key(title), credit) in MODAL_TUNES for credit in credit_keys(credits)):
            buckets.append("modal_jazz")
    key, sections = jams_sections(document, prefer_roman=partition == "rock-corpus")
    return Track(tuple(buckets), key, sections, title, credits, duplicate)


CHOCO_ORDER = (
    "weimar", "schubert-winterreise-score", "schubert-winterreise-audio", "ireal-pro",
    "jaah", "rock-corpus", "rwc-pop", "isophonics", "billboard", "casd", "robbie-williams",
    "uspop2002", "mozart-piano-sonatas", "when-in-rome", "jazz-corpus", "real-book",
    "nottingham", "wikifonia", "biab-internet-corpus",
)


def choco(path, dcml_existing):
    with ZipFile(path) as archive:
        members = defaultdict(list)
        for name in archive.namelist():
            member = Path(name)
            if member.parent.name == "jams" and member.suffix == ".jams":
                members[member.stem.partition("_")[0]].append(name)
        for partition in CHOCO_ORDER:
            for name in sorted(members[partition]):
                yield f"choco/{partition}", choco_track(partition, json.loads(archive.read(name)), dcml_existing)


PITCH_SET_SUFFIX = {
    (4, 7): "maj", (3, 7): "m", (3, 6): "dim", (4, 8): "aug",
    (2, 7): "sus2", (5, 7): "sus4", (7,): "5", (4, 7, 9): "6",
    (3, 7, 9): "m6", (4, 7, 10): "7", (4, 7, 11): "maj7", (3, 7, 10): "m7",
    (3, 6, 10): "m7b5", (3, 6, 9): "dim7", (3, 7, 11): "mmaj7",
    (4, 7, 14): "add9", (4, 7, 10, 14): "9", (4, 7, 11, 14): "maj9", (3, 7, 10, 14): "m9",
    (3, 7, 14): "madd9", (5, 7, 10): "7sus4", (2, 7, 10): "7sus2",
}


def pitch_set_quality(pitches):
    exact = PITCH_SET_SUFFIX.get(tuple(sorted(pitches)))
    if exact:
        return exact
    # Preserve the underlying quality when additional upper extensions are present.
    for intervals in sorted(PITCH_SET_SUFFIX, key=len, reverse=True):
        if len(intervals) >= 2 and set(intervals) <= pitches:
            return PITCH_SET_SUFFIX[intervals]
    return None


SHEET_ARTISTS = {
    **dict.fromkeys(("nintendo", "sega", "game-freak", "pokemon-mystery-dungeon",
                     "the-legend-of-zelda", "super-mario-world", "legend-of-zelda---ocarina-of-time",
                     "mario-party-3", "super-mario-galaxy", "final-fantasy-x-2", "kingdom-hearts",
                     "mario-kart-64", "pokemon-blue-and-red", "league-of-legends"), "game"),
    **dict.fromkeys(("tatsuro-yamashita", "mariya-takeuchi", "maria-takeuchi"), "city_pop"),
    **dict.fromkeys(("claude-debussy", "maurice-ravel", "erik-satie"), "impressionism"),
    "johann-sebastian-bach": "baroque",
}
ANIME_CREDITS = {
    "joe-hisaishi": {"laputa-castle-in-the-sky-main-theme", "merry-go-round-of-life",
                    "path-of-the-wind---totoro", "princess-mononoke-theme", "spirited-away-main-theme"},
    "yoko-kanno": {"cowboy-bebop---rain", "cowboy-bebop-theme"},
    "yugo-kanno": {"il-vento-doro"},
}
CANTOPOP_CREDITS = {("sammi-cheng", "we-grew-this-way")}  # 2019 Cantopop corpus, C1903.


def sheetsage_symbol(event):
    root = event["root_pitch_class"]
    intervals = event["root_position_intervals"]
    if root is None or not intervals:
        return "N"
    pitches, pitch = [0], 0
    for interval in intervals:
        pitch += interval
        pitches.append(pitch)
    suffix = pitch_set_quality(frozenset(pitches[1:]))
    if suffix is None:
        return "?"
    inversion = event["inversion"]
    bass = "/" + PITCH_NAMES[(root + pitches[inversion]) % 12] if 0 < inversion < len(pitches) else ""
    return PITCH_NAMES[root] + suffix + bass


def sheetsage(path):
    with gzip.open(path, "rt", encoding="utf-8") as stream:
        clips = json.load(stream)
    ranked = sorted(clips.items(), key=lambda pair: (
        -len(pair[1]["annotations"]["harmony"] or []), pair[0]))
    for _, clip in ranked:
        annotation, meta = clip["annotations"], clip["hooktheory"]
        artist = meta["artist"]
        bucket = SHEET_ARTISTS.get(artist, "pop")
        if meta["song"] in ANIME_CREDITS.get(artist, ()):
            bucket = "anime_score"
        if (artist, meta["song"]) in CANTOPOP_CREDITS:
            bucket = "cantopop"
        buckets = (bucket,)
        if bucket == "city_pop":
            buckets += ("jpop",)
        if bucket in ("baroque", "impressionism"):
            buckets += ("classical",)
        keys = annotation["keys"] or []
        key = None
        if keys:
            tonic = keys[0]["tonic_pitch_class"]
            steps = keys[0]["scale_degree_intervals"]
            if steps and tonic is not None:
                key = tonic, "minor" if sum(steps[:2]) == 3 else "major"
        sections = [[]]
        boundaries = iter(change["beat"] for change in keys[1:])
        boundary = next(boundaries, float("inf"))
        end = None
        for event in annotation["harmony"] or ():
            change = event["onset"] >= boundary
            while event["onset"] >= boundary:
                boundary = next(boundaries, float("inf"))
            if sections[-1] and (change or (end is not None and event["onset"] > end + 1e-6)):
                sections.append([])
            sections[-1].append(sheetsage_symbol(event))
            end = event["offset"]
        yield Track(buckets, key, sections, meta["song"], (artist,))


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


def collect(dataset_dir, include_supplements=True, include_data2=True):
    counts = defaultdict(lambda: (Counter(), Counter(), Counter()))
    samples, audit, source_summary = Counter(), defaultdict(Counter), {}
    sources = {
        "chordonomicon": chordonomicon(dataset_dir / "chordonomicon/chordonomicon_v2.csv"),
        "jazzstandards": jazzstandards(dataset_dir / "jazzstandards/JazzStandards.json", with_identity=True),
        "jht": jht(dataset_dir / "jht/treebank.json", with_identity=True),
    }
    if include_supplements and (dataset_dir / "pop909").is_dir():
        sources["pop909"] = pop909(dataset_dir / "pop909")
    dcml_existing = {}
    for name, bucket in DCML_SOURCES.items():
        if include_supplements and (dataset_dir / name).is_dir():
            sources[name] = dcml(dataset_dir / name, bucket)
            dcml_existing[name] = {
                file.name.removesuffix(".harmonies.tsv") for file in (dataset_dir / name).glob("*.harmonies.tsv")
            }
    archive = dataset_dir / "choco/choco-v1.0.0-data.zip"
    piano = dataset_dir / "dcml-tonal-piano/dcml_corpora.zip"
    chorales = dataset_dir / "bcmh/BCMH_dataset.zip"
    sheet = dataset_dir / "sheetsage/Hooktheory.json.gz"
    has_data2 = include_supplements and include_data2
    has_classical_supplements = has_data2 and any(path.is_file() for path in (archive, piano, chorales, sheet))
    supplements = {}
    if has_data2:
        if chorales.is_file():
            supplements["bcmh"] = bcmh(chorales)
        if piano.is_file():
            for source, track in tonal_piano(piano, dcml_existing):
                supplements.setdefault(source, []).append(track)
        if archive.is_file():
            for source, track in choco(archive, dcml_existing):
                supplements.setdefault(source, []).append(track)
        if sheet.is_file():
            supplements["sheetsage"] = sheetsage(sheet)
    sources.update(supplements)
    index = SongIndex()
    for name, songs in sources.items():
        read, used, inferred = 0, 0, 0
        for song in songs:
            read += 1
            track = song if isinstance(song, Track) else None
            buckets, key, raw = song[:3]
            if not buckets:
                continue
            if has_classical_supplements and name in DCML_SOURCES:
                buckets = (*buckets, "classical")
            sections = list(normalized_sections(raw, name, audit[name]))
            if not any(len(section) >= 2 for section in sections):
                continue
            if track is not None:
                if name in supplements:
                    duplicate = track.known_duplicate or index.find(track)
                    if duplicate:
                        audit[name]["duplicates"] += 1
                        audit[name]["duplicate:" + duplicate] += 1
                        continue
                index.add(track, name)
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


def build(dataset_dir, output, report, include_supplements=True, include_data2=True):
    counts, samples, audit, source_summary = collect(dataset_dir, include_supplements, include_data2)
    has_classical_supplements = any(source.startswith(("choco/", "tonal-piano/")) or source in ("bcmh", "sheetsage")
                                   for source in source_summary)
    tables = {
        key: [prune(counter, minimum, top, contexts) for counter, minimum, top, contexts
              in zip(value, MIN_COUNTS, TOP_NEXT, TOP_CONTEXTS)]
        for key, value in sorted(counts.items()) if has_classical_supplements or key.split(":")[0] != "classical"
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
        "| 来源 | 读取曲目／片段 | 纳入统计 | 排除重复 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for source, (read, used, inferred) in source_summary.items():
        counts = audit[source]
        lines.append(f"| {source} | {read:,} | {used:,} | {counts['duplicates']:,} | {inferred:,} | {counts['parsed']:,} | {counts['unknown']:,} | {counts['slash']:,} |")
    duplicates = Counter()
    for counts in audit.values():
        for key, count in counts.items():
            if isinstance(key, str) and key.startswith("duplicate:"):
                duplicates[key.removeprefix("duplicate:")] += count
    if duplicates:
        lines.extend(["", f"共排除 {sum(duplicates.values()):,} 条重复。保留记录来源为 "
                      + "、".join(f"{source} {count:,}" for source, count in sorted(duplicates.items())) + "。"])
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
    parser.add_argument("--before-data2", action="store_true", help="Use the corpus set before the ChoCo expansion")
    args = parser.parse_args()
    build(args.datasets, args.output, args.report, not args.base_only, not args.before_data2)


if __name__ == "__main__":
    main()
