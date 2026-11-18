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
BUCKETS = ("pop", "rock", "rnb", "ballad", "film", "jazz", "swing", "bossa",
           "ballad_jazz", "waltz", "neosoul", "gospel")
MIN_COUNTS = (3, 5, 8)
TOP_NEXT = (10, 8, 6)
TOP_CONTEXTS = (144, 112, 72)
REQUIRED_BYTES = 1_500_000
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


def chordonomicon_buckets(main, tags):
    tags = tags.lower()
    rock = main in {"rock", "pop rock", "punk", "metal"} or (main == "alternative" and "rock" in tags)
    soul = main == "soul" or re.search(r"\b(?:r&b|soul)\b", tags)
    neo = bool(re.search(r"\bneo[- ]?soul\b", tags))
    gospel = bool(re.search(r"\bgospel\b", tags))
    swing = bool(re.search(r"\b(?:bebop|hard bop|swing jazz)\b", tags))
    bossa = bool(re.search(r"\b(?:bossa nova|latin jazz|samba jazz)\b", tags))
    ballad = bool(re.search(r"\b(?:ballads?|acoustic pop|piano rock|soft rock)\b", tags))
    film = bool(re.search(r"\b(?:soundtrack|film score|cinematic)\b", tags))
    return tuple(bucket for bucket, matches in zip(BUCKETS, (
        main in {"pop", "pop rock"}, rock, soul or neo, ballad, film,
        main == "jazz" or swing or bossa, swing, bossa, False, False, neo, gospel,
    )) if matches)


def chordonomicon(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for row in csv.DictReader(stream):
            buckets = chordonomicon_buckets(row["main_genre"], f'{row["genres"]} {row["rock_genre"]}')
            if buckets:
                yield buckets, None, [row["chords"].split()]
            else:
                yield (), None, ()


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


def collect(dataset_dir):
    counts = defaultdict(lambda: (Counter(), Counter(), Counter()))
    samples, audit, source_summary = Counter(), defaultdict(Counter), {}
    for name, reader, filename in (
        ("chordonomicon", chordonomicon, "chordonomicon_v2.csv"),
        ("jazzstandards", jazzstandards, "JazzStandards.json"),
        ("jht", jht, "treebank.json"),
    ):
        read, used, inferred = 0, 0, 0
        for buckets, key, raw in reader(dataset_dir / name / filename):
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
                samples[bucket_mode, "tokens"] += token_count
                for total, local in zip(counts[bucket_mode], song_counts):
                    total.update(local)
        source_summary[name] = (read, used, inferred)
    return counts, samples, audit, source_summary


def compact(value):
    return json.dumps(value, separators=(",", ":"), ensure_ascii=True)


def build(dataset_dir, output, report):
    counts, samples, audit, source_summary = collect(dataset_dir)
    tables = {
        key: [prune(counter, minimum, top, contexts) for counter, minimum, top, contexts
              in zip(value, MIN_COUNTS, TOP_NEXT, TOP_CONTEXTS)]
        for key, value in sorted(counts.items())
    }
    lines = [
        "// Generated by tools/chord-stats/build_chord_stats.py.",
        "// Non-commercial aggregate corpus statistics. See docs/chord-stats.md (CC BY-NC-SA 4.0).",
        f"export const chordStatQualities = {compact(QUALITIES)} as const;",
        "export const chordStatTables: Readonly<Record<string, string>> = {",
        *(f"  {compact(key)}: {compact(compact(table))}," for key, table in tables.items()),
        "};",
        "",
    ]
    data = "\n".join(lines).encode("utf-8")
    if len(data) > REQUIRED_BYTES:
        raise ValueError(f"Model is {len(data):,} bytes, exceeding {REQUIRED_BYTES:,}")
    report.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    report.write_text(statistics(samples, audit, source_summary, tables, data), encoding="utf-8", newline="\n")


def statistics(samples, audit, source_summary, tables, data):
    lines = [
        f"生成的 TypeScript 模型为 {len(data):,} 字节，gzip（级别 9）为 {len(gzip.compress(data, mtime=0)):,} 字节。",
        "",
        "| 来源 | 读取曲目 | 纳入统计 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for source, (read, used, inferred) in source_summary.items():
        counts = audit[source]
        lines.append(f"| {source} | {read:,} | {used:,} | {inferred:,} | {counts['parsed']:,} | {counts['unknown']:,} | {counts['slash']:,} |")
    lines += [
        "",
        "| 桶 | 大调曲目 | 小调曲目 | 大调 token | 小调 token | 词表 token | 保留转移 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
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
        lines.append(f"| {bucket} | {' | '.join(f'{n:,}' for n in [*song_counts, *tokens, len(vocabulary), retained])} |")
    parsed = sum(counts["parsed"] for counts in audit.values())
    lines += [
        "", "占比以三个来源已解析的和弦符号总数为分母。等价写法不计入有损归并。", "",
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
    parser.add_argument("--output", type=Path, default=Path("ui/src/lib/chordStats.ts"))
    parser.add_argument("--report", type=Path, required=True, help="Markdown statistics fragment")
    args = parser.parse_args()
    build(args.datasets, args.output, args.report)


if __name__ == "__main__":
    main()
