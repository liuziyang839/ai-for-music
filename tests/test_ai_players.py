"""Acceptance against the shared native player engine and the real host."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import math
import os
from pathlib import Path
import random
import shutil
import site
import statistics
import subprocess
import sys
import time
import traceback
import uuid

ROOT = Path(__file__).resolve().parents[1]
STYLES = ("pop", "rock", "rnb", "lofi", "electronic", "jazz", "funk", "bossa")
KINDS = ("drummer", "bass", "keyboard")
PIECES = ("kick", "snare", "closedHat", "openHat", "toms", "crash", "percussion", "clap")
QUALITIES = {"major": (0, 4, 7), "minor": (0, 3, 7), "diminished": (0, 3, 6),
             "augmented": (0, 4, 8), "sus2": (0, 2, 7), "sus4": (0, 5, 7),
             "dominant7": (0, 4, 7, 10), "major7": (0, 4, 7, 11), "minor7": (0, 3, 7, 10)}


def write_report(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf8")


def fingerprint(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@contextmanager
def engine_fixture(executable):
    process = subprocess.Popen([str(executable)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, encoding="utf8",
                               creationflags=subprocess.CREATE_NO_WINDOW)

    def call(**params):
        process.stdin.write(json.dumps(params) + "\n")
        process.stdin.flush()
        line = process.stdout.readline()
        assert line, (process.poll(), process.stderr.read() if process.poll() is not None else "no response")
        return json.loads(line)

    try:
        yield call
    finally:
        process.stdin.close()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait(timeout=10)
        process.stdout.close()
        process.stderr.close()


def progression(rng, count=8, bar_length=4):
    chords = []
    for i in range(count):
        root = rng.randrange(12)
        quality = rng.choice(tuple(QUALITIES))
        chords.append({"startBeat": i * bar_length, "endBeat": (i + 1) * bar_length,
                       "root": root, "pitchClasses": [(root + step) % 12 for step in QUALITIES[quality]]})
    return chords


def generated(call, **params):
    response = call(**params)
    assert response["ok"], response
    return response


def engine_checks(call, check):
    def determinism():
        rng = random.Random(20261113)
        durations = []
        for index in range(100):
            params = dict(kind=KINDS[index % 3], style=rng.choice(STYLES), complexity=rng.random(),
                          energy=rng.random(), fill=rng.random(), swing=rng.uniform(.5, .75),
                          humanize=rng.random(), seed=rng.randrange(2**32), chords=progression(rng),
                          texture=rng.choice(("block", "arpeggio", "syncopated")))
            a, b = generated(call, **params), generated(call, **params)
            assert a["notes"] == b["notes"], index
            c = generated(call, **{**params, "seed": (params["seed"] + 1) % 2**32})
            assert a["notes"] != c["notes"], index
            assert a["workerThread"]
            durations.extend((a["milliseconds"], b["milliseconds"], c["milliseconds"]))
        return {"parameterSets": 100, "generations": 300, "maximumMs": max(durations)}

    check("determinism", determinism)

    def drums():
        metrics = {}
        for style in STYLES:
            counts = [[] for _ in range(8)]
            maximum_grid_error = 0
            for complexity in (0, .1, .2, .3, .4, .5, .6, .7, .8, .9, 1):
                notes = generated(call, style=style, complexity=complexity, humanize=0,
                                  swing=.63, seed=928341, fill=1)["notes"]
                for bar in range(8):
                    counts[bar].append(sum(bar * 4 <= n["gridBeat"] < (bar + 1) * 4 for n in notes))
                for n in notes:
                    step = round(n["gridBeat"] * 4)
                    target = step * .25 + (.25 * (2 * .63 - 1) if step % 2 else 0)
                    maximum_grid_error = max(maximum_grid_error, abs(n["startBeat"] - target) * 960)
            assert all(row == sorted(row) for row in counts), (style, counts)
            assert maximum_grid_error <= 1, (style, maximum_grid_error)
            soft = generated(call, style=style, energy=.1, humanize=0, seed=583)["notes"]
            loud = generated(call, style=style, energy=.9, humanize=0, seed=583)["notes"]
            assert statistics.mean(n["velocity"] for n in loud) > statistics.mean(n["velocity"] for n in soft)
            backbeats = [n for n in loud if n["pitch"] in (38, 39)]
            ratio = sum(abs(n["gridBeat"] % 4 - 1) < 1e-8 or abs(n["gridBeat"] % 4 - 3) < 1e-8
                        for n in backbeats) / len(backbeats)
            assert ratio >= .95, (style, ratio)
            for piece in range(8):
                enabled = [False] * 8
                enabled[piece] = True
                isolated = generated(call, style=style, complexity=1, fill=1, energyLift=.15,
                                     pieces=enabled, humanize=0)["notes"]
                allowed = ({36}, {38}, {42}, {46}, {45, 47, 50}, {49}, {37}, {39})[piece]
                assert isolated and all(n["pitch"] in allowed for n in isolated), (style, piece)
            metrics[style] = {"countsPerBar": counts, "gridErrorTicks": maximum_grid_error,
                              "backbeatRatio": ratio,
                              "softVelocity": statistics.mean(n["velocity"] for n in soft),
                              "loudVelocity": statistics.mean(n["velocity"] for n in loud)}
        return metrics

    check("drummer", drums)

    def fills():
        occurrences = 0
        for seed in range(200):
            notes = generated(call, seed=seed, fill=.25, humanize=0)["notes"]
            filled_bars = {int(n["gridBeat"] // 4) for n in notes if n["fill"]}
            assert filled_bars <= {3, 7}
            occurrences += len(filled_bars)
        fraction = occurrences / 400
        assert .20 <= fraction <= .30, fraction
        none = generated(call, fill=0)["notes"]
        always = generated(call, fill=1)["notes"]
        assert not any(n["fill"] for n in none)
        assert {int(n["gridBeat"] // 4) for n in always if n["fill"]} == {3, 7}
        low = generated(call, energy=.4, energyLift=0)["notes"]
        chorus = generated(call, energy=.4, energyLift=.14)["notes"]
        assert statistics.mean(n["velocity"] for n in chorus) > statistics.mean(n["velocity"] for n in low)
        return {"sectionEnds": 400, "fills": occurrences, "frequency": fraction}

    check("fills_and_sections", fills)

    def bass():
        rng = random.Random(290384)
        metrics = {}
        for style in STYLES:
            chords = progression(rng)
            notes = generated(call, kind="bass", style=style, chords=chords, complexity=1,
                              low=28, high=52, humanize=0)["notes"]
            strong = [n for n in notes if abs(n["gridBeat"] - round(n["gridBeat"])) < 1e-8]
            ratio = sum(n["pitch"] % 12 in chords[min(7, int(n["gridBeat"] // 4))]["pitchClasses"]
                        for n in strong) / len(strong)
            assert ratio >= .95, (style, ratio)
            assert all(28 <= n["pitch"] <= 52 for n in notes)
            for chord in chords:
                first = next(n for n in notes if abs(n["gridBeat"] - chord["startBeat"]) < 1e-8)
                assert first["pitch"] % 12 in chord["pitchClasses"], (style, chord, first)
            drum_notes = generated(call, kind="drummer", style=style, complexity=.7, swing=.61,
                                   seed=87413, humanize=.4)["notes"]
            kicks = [n["startBeat"] for n in drum_notes if n["pitch"] == 36]
            followed = generated(call, kind="bass", style=style, followKick=True, kicks=kicks,
                                 chords=chords, humanize=.4, swing=.61)["notes"]
            follow_ratio = sum(any(abs(n["startBeat"] - at) < 1 / 960 for at in kicks)
                               for n in followed) / len(followed)
            assert follow_ratio >= .8, (style, follow_ratio)
            metrics[style] = {"strongChordRatio": ratio, "kickOnsetRatio": follow_ratio}
        return metrics

    check("bass", bass)

    def keyboard():
        rng = random.Random(503981)
        metrics = {}
        for style in STYLES:
            chords = progression(rng, count=32)
            for texture in ("block", "arpeggio", "syncopated"):
                notes = generated(call, kind="keyboard", style=style, chords=chords, bars=32,
                                  texture=texture, low=48, high=84, humanize=0)["notes"]
                assert all(48 <= n["pitch"] <= 84 for n in notes)
                assert all(n["pitch"] % 12 in chords[int(n["gridBeat"] // 4)]["pitchClasses"] for n in notes)
                if texture == "block":
                    voices = [sorted(n["pitch"] for n in notes if abs(n["gridBeat"] - chord["startBeat"]) < 1e-8)
                              for chord in chords]
                    movements = [statistics.mean(abs(a - b) for a, b in zip(before, after))
                                 for before, after in zip(voices, voices[1:])]
                    assert all(len(v) == 3 for v in voices)
                    assert statistics.mean(movements) <= 3, (style, movements)
                    metrics[style] = {"meanVoiceMovementSemitones": statistics.mean(movements),
                                      "maximumTransitionMean": max(movements)}
        return metrics

    check("keyboard", keyboard)

    def groove():
        offsets = [0, .085, -.025, .07, .02, .095, -.02, .06] * 2
        rng = random.Random(82376)
        metrics = {}
        for kind in ("drummer", "bass"):
            notes = generated(call, kind=kind, complexity=1, humanize=.2, groove=offsets)["notes"]
            errors, baseline = [], []
            for n in notes:
                index = round(n["gridBeat"] * 4)
                target = n["gridBeat"] + offsets[index % len(offsets)]
                target = max(math.floor(n["gridBeat"] / 4) * 4, min(math.floor(n["gridBeat"] / 4) * 4 + 4 - 1/960, target))
                errors.append(abs(n["startBeat"] - target))
                baseline.append(abs(n["gridBeat"] + rng.uniform(-.125, .125) - target))
            error, random_error = statistics.mean(errors), statistics.mean(baseline)
            assert error < .5 * random_error, (kind, error, random_error)
            metrics[kind] = {"meanDeviationBeats": error, "randomBaselineBeats": random_error,
                             "ratio": error / random_error}
        return metrics

    check("groove_follow", groove)

    def boundaries():
        cases = 0
        for length in (1.5, 3, 3.5, 4, 5, 7):
            for kind in KINDS:
                params = dict(kind=kind, barLength=length, humanize=1, complexity=1,
                              chords=progression(random.Random(4421), bar_length=length))
                notes = generated(call, **params)["notes"]
                assert all(n["startBeat"] >= 0 and n["lengthBeats"] > 0
                           and n["startBeat"] + n["lengthBeats"] <= 8 * length + 1e-8 for n in notes)
                cases += 1
        for params in ({"complexity": -1}, {"energy": 1.01}, {"fill": -1}, {"swing": .49},
                       {"humanize": 2}, {"style": "missing"}, {"low": 70, "high": 50},
                       {"kind": "keyboard", "low": 72, "high": 60}):
            assert not call(**params)["ok"], params
        assert generated(call, pieces=[False] * 8)["notes"] == []
        clipped = generated(call, startBeat=1.23, barLength=2.77, bars=1, gridOrigin=0, swing=.63, complexity=1,
                            humanize=0, energyLift=.14)["notes"]
        for note in clipped:
            step = round(note["gridBeat"] * 4)
            target = step * .25 + (.25 * (2 * .63 - 1) if step % 2 else 0)
            assert abs(note["startBeat"] - target) * 960 <= 1
        narrow = generated(call, kind="keyboard", low=60, high=72, humanize=0)["notes"]
        assert narrow and all(60 <= note["pitch"] <= 72 for note in narrow)
        return {"meterCases": cases, "invalidCases": 8, "silentPieces": True, "clippedGrid": True, "oneOctaveKeyboard": True}

    check("boundaries_and_validation", boundaries)

    def performance():
        metrics = {}
        for kind in KINDS:
            times = [generated(call, kind=kind, complexity=1, humanize=1, iterations=40)["milliseconds"]
                     for _ in range(5)]
            assert max(times) <= 50, (kind, times)
            metrics[kind] = {"medianMs": statistics.median(times), "maximumMs": max(times),
                             "bars": 8, "iterationsPerSample": 40, "workerThread": True}
        return metrics

    check("performance", performance)


def clip_state(host, clip_id):
    return next(clip for track in host.read()["tracks"] for clip in track["clips"] if clip["id"] == clip_id)


def note_values(clip):
    return sorted((n["pitch"], round(n["startBeat"], 8), round(n["lengthBeats"], 8), n["velocity"])
                  for n in clip["notes"])


def _pid_alive(pid):
    if not isinstance(pid, int) or pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        handle = kernel.OpenProcess(0x1000, False, pid)
        if not handle:
            return ctypes.get_last_error() == 5
        try:
            code = wintypes.DWORD()
            return bool(kernel.GetExitCodeProcess(handle, ctypes.byref(code)) and code.value == 259)
        finally:
            kernel.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


@contextmanager
def realtime_lock():
    path = ROOT / ".runtime/locks/realtime.lock"
    path.parent.mkdir(parents=True, exist_ok=True)
    owner = json.dumps({"lane": "ai-players", "pid": os.getpid()})
    while True:
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL)
            with os.fdopen(fd, "w", encoding="utf8") as stream:
                stream.write(owner)
            break
        except FileExistsError:
            try:
                existing = json.loads(path.read_text(encoding="utf8"))
                if not _pid_alive(existing.get("pid", 0)):
                    path.unlink(missing_ok=True)
                    continue
            except (OSError, ValueError):
                pass
            time.sleep(2)
    try:
        yield
    finally:
        try:
            if path.exists() and json.loads(path.read_text(encoding="utf8")).get("pid") == os.getpid():
                path.unlink(missing_ok=True)
        except (OSError, ValueError):
            pass


@contextmanager
def player_host(executable, *, inputs=False):
    from test_v3 import native_host
    workspace = None
    passed = False
    try:
        with native_host(executable, inputs=inputs, audio_config={} if inputs else None) as host:
            workspace = host.workspace
            yield host
        passed = True
    finally:
        if workspace and passed:
            assert workspace.resolve().is_relative_to((ROOT / ".runtime").resolve())
            shutil.rmtree(workspace)


def host_checks(args, check):
    from integration import wait_for_job
    from test_v3 import stable, wait_until

    def create_and_history():
        with player_host(args.exe) as h:
            initial = h.read()
            assert h.read("players.list")["players"] == []
            assert h.read()["revision"] == initial["revision"]
            players = [h.edit("players.create", {"kind": kind, "humanize": 0}) for kind in KINDS]
            assert len(h.read()["tracks"]) == 3
            assert h.track(players[0]["trackId"])["plugins"][0]["builtinType"] == "afm_drum_machine"
            assert all(h.track(p["trackId"])["plugins"][0]["type"] == "instrument" for p in players)
            catalog = h.read("players.list")
            assert len(catalog["styles"]) == 8 and len(catalog["players"]) == 3
            assert all(p["harmonySource"] == "project_key" and p["workerThread"] for p in catalog["players"])
            cid = players[1]["clipId"]
            before = clip_state(h, cid)
            h.edit("players.set", {"clipId": cid, "complexity": .93, "energy": .82, "seed": 4294967295})
            after = clip_state(h, cid)
            assert before["notes"] != after["notes"] and after["player"]["seed"] == 4294967295
            h.edit("edit.undo")
            assert clip_state(h, cid) == before
            h.edit("edit.redo")
            assert clip_state(h, cid) == after
            revision = h.read()["revision"]
            request_id = str(uuid.uuid4())
            first = h.client.request("players.regenerate", {"clipId": cid}, expected_revision=revision, request_id=request_id)
            second = h.client.request("players.regenerate", {"clipId": cid}, expected_revision=revision, request_id=request_id)
            assert first == second and first["ok"] and clip_state(h, cid)["player"]["seed"] == 0
            assert clip_state(h, cid)["notes"] != after["notes"]
            h.edit("edit.undo")
            assert clip_state(h, cid) == after
            h.edit("edit.redo")
            project = h.read()["projectPath"]
            saved = stable(h.read()["tracks"])
            h.edit("project.save")
            h.edit("project.open", {"path": project})
            assert stable(h.read()["tracks"]) == saved
            return {"players": 3, "catalogStyles": 8, "seedWrapAndRetry": True, "historyAndReopen": True,
                    "generationMs": [p["generationMs"] for p in players]}

    check("host_creation_history_and_save", create_and_history)

    def validation():
        with player_host(args.exe) as h:
            p = h.edit("players.create", {"kind": "drummer", "lengthBeats": 8})
            invalid = [("players.create", {"kind": "unknown"}), ("players.create", {"kind": "keyboard", "low": 76, "high": 72}),
                       ("players.create", {"kind": "bass", "lengthBeats": 5000}), ("players.create", {"kind": "bass", "seed": -1}),
                       ("players.create", {"kind": "bass", "seed": 1.5}), ("players.create", {"kind": "bass", "seed": True}),
                       ("players.set", {"clipId": p["clipId"], "energy": 2}), ("players.set", {"clipId": p["clipId"], "fill": -1}),
                       ("players.set", {"clipId": p["clipId"], "pieces": {"kick": 1}}),
                       ("players.set", {"clipId": p["clipId"], "pieces": {"unknown": True}}),
                       ("players.set", {"clipId": p["clipId"], "grooveTrackId": p["trackId"]}),
                       ("players.set", {"clipId": p["clipId"], "typo": .5}),
                       ("players.regenerate", {"clipId": "missing"}), ("players.convert", {"clipId": "missing"}),
                       ("midi.set_notes", {"clipId": p["clipId"], "notes": []}),
                       ("midi.humanize", {"clipId": p["clipId"], "time": 12})]
            for method, params in invalid:
                before = h.read()
                result = h.client.request(method, params, expected_revision=before["revision"])
                assert not result["ok"], (method, params, result)
                after = h.read()
                assert all(stable(before[key]) == stable(after[key]) for key in ("tracks", "revision", "undo", "redo")), result
            return {"atomicRejections": len(invalid)}

    check("host_parameter_validation", validation)

    def harmony_and_sections():
        with player_host(args.exe) as h:
            h.edit("harmony.replace", {"chords": [{"startBeat": 4 * i, "endBeat": 4 * i + 4, "root": 0, "quality": "major"} for i in range(8)]})
            d, b, k = [h.edit("players.create", {"kind": kind, "humanize": 0, "fill": 1}) for kind in KINDS]
            before = {p["clipId"]: clip_state(h, p["clipId"]) for p in (d, b, k)}
            chords = [{key: value for key, value in chord.items() if key not in ("symbol", "pitchClasses")}
                      for chord in h.read()["harmony"]["chords"]]
            chords[2].update(root=2, quality="minor")
            h.edit("harmony.replace", {"chords": chords})
            after = {p["clipId"]: clip_state(h, p["clipId"]) for p in (d, b, k)}
            assert before[d["clipId"]]["notes"] == after[d["clipId"]]["notes"]
            stats = {p["clipId"]: p for p in h.read("players.list")["players"]}
            assert stats[b["clipId"]]["updatedBars"] == [8]
            assert set(stats[k["clipId"]]["updatedBars"]) <= {8, 12}
            for player in (b, k):
                prior, current = before[player["clipId"]], after[player["clipId"]]
                assert [n for n in prior["notes"] if not 8 <= n["startBeat"] < 16] == [n for n in current["notes"] if not 8 <= n["startBeat"] < 16]
                assert all(n["pitch"] % 12 in (2, 5, 9) for n in current["notes"] if 8 <= n["startBeat"] < 12)
                assert current["notes"] != prior["notes"]
            h.edit("edit.undo")
            assert all(clip_state(h, p["clipId"]) == before[p["clipId"]] for p in (d, b, k))
            h.edit("edit.redo")
            assert all(clip_state(h, p["clipId"]) == after[p["clipId"]] for p in (d, b, k))
            baseline = clip_state(h, d["clipId"])["notes"]
            h.edit("marker.set", {"name": "Verse", "startBeat": 0, "endBeat": 16})
            h.edit("marker.set", {"name": "Chorus", "startBeat": 16, "endBeat": 32})
            changed = clip_state(h, d["clipId"])["notes"]
            assert [n for n in baseline if n["startBeat"] < 12] == [n for n in changed if n["startBeat"] < 12]
            assert statistics.mean(n["velocity"] for n in changed if n["startBeat"] >= 16) > statistics.mean(n["velocity"] for n in baseline if n["startBeat"] >= 16)
            assert {int(n["startBeat"] // 4) for n in changed if n["pitch"] in (45, 47, 50)} == {3, 7}
            return {"bassUpdatedBars": stats[b["clipId"]]["updatedBars"], "keyboardUpdatedBars": stats[k["clipId"]]["updatedBars"],
                    "unchangedBarsPreserved": True, "chorusLift": True, "sectionEndFills": [3, 7]}

    check("host_incremental_harmony_and_sections", harmony_and_sections)

    def key_follow():
        with player_host(args.exe) as h:
            p = h.edit("players.create", {"kind": "bass", "humanize": 0})
            before = clip_state(h, p["clipId"])
            h.edit("project.key", {"root": 2, "mode": "minor"})
            after = clip_state(h, p["clipId"])
            assert before["notes"] != after["notes"]
            assert after["notes"][0]["pitch"] % 12 == 2
            assert all(n["pitch"] % 12 in (2, 4, 5, 7, 9, 10, 0) for n in after["notes"])
            h.edit("edit.undo")
            assert clip_state(h, p["clipId"]) == before
            return {"projectKey": "D minor", "source": p["harmonySource"]}

    check("host_project_key_follow", key_follow)

    def detected_harmony():
        with player_host(args.exe) as h:
            h.edit("harmony.replace", {"chords": [{"startBeat": 0, "endBeat": 4, "root": 0, "quality": "major"}]})
            h.edit("players.create", {"kind": "keyboard", "lengthBeats": 4, "humanize": 0, "fill": 0})
            render = wait_for_job(h.client, h.edit("render.start", {"startBeat": 0, "endBeat": 4})["jobId"])
            assert render["ok"]
            analysis = h.read("analysis.audio_to_midi", {"path": render["path"], "mode": "harmony"})
            result = wait_for_job(h.client, analysis["jobId"])
            assert result["ok"] and len(result["notes"]) >= 3, result
            applied = h.edit("analysis.apply_midi", analysis)
            h.edit("harmony.replace", {"chords": []})
            h.edit("project.key", {"root": 2, "mode": "minor"})
            player = h.edit("players.create", {"kind": "bass", "lengthBeats": 4, "humanize": 0})
            assert player["harmonySource"] == "detected", player
            assert all(n["pitch"] % 12 in (0, 4, 7) for n in clip_state(h, player["clipId"])["notes"])
            h.edit("clip.delete", {"clipIds": [applied["clipId"]]})
            current = next(p for p in h.read("players.list")["players"] if p["clipId"] == player["clipId"])
            assert current["harmonySource"] == "project_key"
            assert clip_state(h, player["clipId"])["notes"][0]["pitch"] % 12 == 2
            return {"analysisNotes": len(result["notes"]), "detectedPriority": True, "fallbackAfterDeletion": True}

    check("host_detected_harmony_priority", detected_harmony)

    def live_gestures():
        from test_pdc import metrics
        with realtime_lock(), player_host(args.exe, inputs=True) as h:
            p = h.edit("players.create", {"kind": "drummer"})
            cid = p["clipId"]
            initial = clip_state(h, cid)
            revision = h.read()["revision"]
            h.edit("players.set", {"clipId": cid, "phase": "begin", "gestureId": "cancel"})
            h.edit("players.set", {"clipId": cid, "phase": "update", "gestureId": "cancel", "complexity": .9, "energy": .9})
            assert clip_state(h, cid)["notes"] != initial["notes"] and h.read()["revision"] == revision
            h.edit("players.set", {"clipId": cid, "phase": "cancel", "gestureId": "cancel"})
            assert clip_state(h, cid) == initial and h.read()["revision"] == revision
            h.edit("transport.loop", {"startBeat": 0, "endBeat": 32, "enabled": True})
            h.edit("transport.play")
            wait_until(lambda: h.metrics().get("frames", 0) > 4800 and "callbackOverruns" in h.metrics() and h.read()["playing"], "Player playback did not start")
            baseline = metrics(h)
            revision = h.read()["revision"]
            h.edit("players.set", {"clipId": cid, "phase": "begin", "gestureId": "drag"})
            timings = []
            for i in range(60):
                at = time.perf_counter()
                h.edit("players.set", {"clipId": cid, "phase": "update", "gestureId": "drag",
                                        "complexity": .2 + .7 * i / 59, "energy": .3 + .6 * i / 59})
                timings.append((time.perf_counter() - at) * 1000)
            h.edit("players.set", {"clipId": cid, "phase": "end", "gestureId": "drag", "complexity": .9, "energy": .9})
            final = clip_state(h, cid)
            assert h.read()["revision"] == revision + 1
            time.sleep(.15)
            audio = metrics(h)
            assert audio["frames"] > baseline["frames"]
            assert audio["callbackOverruns"] == baseline["callbackOverruns"] == 0, audio
            assert audio["captureOverflows"] == 0, audio
            h.edit("edit.undo")
            assert clip_state(h, cid) == initial
            h.edit("edit.redo")
            assert clip_state(h, cid) == final
            h.edit("transport.stop")
            h.edit("players.set", {"clipId": cid, "phase": "begin", "gestureId": "interleaved"})
            h.edit("players.set", {"clipId": cid, "phase": "update", "gestureId": "interleaved", "energy": .2})
            h.edit("track.gain", {"trackId": p["trackId"], "db": -6})
            h.edit("players.set", {"clipId": cid, "phase": "end", "gestureId": "interleaved"})
            assert h.track(p["trackId"])["gainDb"] == -6
            h.edit("edit.undo")
            assert h.track(p["trackId"])["gainDb"] == -12 and clip_state(h, cid)["player"]["energy"] == .2
            h.edit("edit.undo")
            assert clip_state(h, cid) == final
            return {"updates": 60, "revisionSteps": 1, "callbackOverruns": audio["callbackOverruns"],
                    "captureOverflows": audio["captureOverflows"], "commandMedianMs": statistics.median(timings),
                    "commandMaximumMs": max(timings)}

    check("host_live_gesture_and_audio", live_gestures)

    def geometry_and_conversion():
        with player_host(args.exe) as h:
            p = h.edit("players.create", {"kind": "bass", "humanize": 0, "lengthBeats": 8})
            cid = p["clipId"]
            h.edit("clip.move", {"clipId": cid, "startBeat": 4})
            assert clip_state(h, cid)["offsetBeats"] == 0
            h.edit("clip.resize", {"clipId": cid, "startBeat": 4.5, "lengthBeats": 6})
            assert clip_state(h, cid)["offsetBeats"] == 0 and clip_state(h, cid)["notes"]
            right = h.edit("clip.split", {"clipId": cid, "beat": 7})["clipIds"][1]
            assert clip_state(h, right)["player"] and clip_state(h, right)["offsetBeats"] == 0
            copy = h.edit("track.duplicate", {"trackId": p["trackId"]})["trackId"]
            assert len(h.track(copy)["clips"]) == 2 and all(c.get("player") for c in h.track(copy)["clips"])
            original = clip_state(h, right)
            h.edit("players.convert", {"clipId": right})
            converted = clip_state(h, right)
            assert "player" not in converted and converted["notes"] == original["notes"]
            h.edit("edit.undo")
            assert clip_state(h, right) == original
            h.edit("edit.redo")
            assert clip_state(h, right) == converted
            h.edit("midi.set_notes", {"clipId": right, "notes": []})
            assert clip_state(h, right)["notes"] == []
            target = h.edit("midi.add", {"trackId": p["trackId"], "startBeat": 16, "lengthBeats": 8, "notes": []})["clipId"]
            result = h.edit("players.generate", {"clipId": target, "kind": "keyboard", "humanize": 0, "texture": "arpeggio"})
            stamped = clip_state(h, target)
            assert "player" not in stamped and len(stamped["notes"]) == result["noteCount"] > 0
            h.edit("edit.undo")
            assert clip_state(h, target)["notes"] == []
            h.edit("edit.redo")
            assert clip_state(h, target) == stamped
            return {"moveTrimSplit": True, "duplicatePlayers": 2, "exactConversion": True, "generateOnce": True}

    check("host_geometry_conversion_and_copy", geometry_and_conversion)

    def references():
        with player_host(args.exe) as h:
            reference = h.edit("track.add", {"kind": "instrument", "name": "Groove reference"})["trackId"]
            offsets = [0, .085, -.025, .07, .02, .095, -.02, .06] * 16
            notes = [{"pitch": 36, "startBeat": i * .25 + offset, "lengthBeats": .08, "velocity": 90} for i, offset in enumerate(offsets)]
            source = h.edit("midi.add", {"trackId": reference, "startBeat": 0, "lengthBeats": 32, "notes": notes})["clipId"]
            p = h.edit("players.create", {"kind": "drummer", "grooveTrackId": reference, "humanize": 0, "complexity": 1})
            def deviation(events):
                return statistics.mean(min(abs(n["startBeat"] - ref["startBeat"]) for ref in notes) for n in events)
            actual = deviation(clip_state(h, p["clipId"])["notes"])
            baseline = statistics.mean(abs(random.Random(i).uniform(-.125, .125) - offset) for i, offset in enumerate(offsets))
            assert actual < baseline * .5, (actual, baseline)
            b = h.edit("players.create", {"kind": "bass", "followKick": True, "kickTrackId": p["trackId"], "humanize": 0})
            kicks = [n["startBeat"] for n in clip_state(h, p["clipId"])["notes"] if n["pitch"] == 36]
            bass = clip_state(h, b["clipId"])["notes"]
            ratio = sum(any(abs(n["startBeat"] - at) <= 1 / 960 for at in kicks) for n in bass) / len(bass)
            assert ratio >= .8, ratio
            before = clip_state(h, p["clipId"])
            notes[1]["startBeat"] += .02
            h.edit("midi.set_notes", {"clipId": source, "notes": notes})
            changed = clip_state(h, p["clipId"])
            assert changed["notes"] != before["notes"]
            assert [n for n in changed["notes"] if n["startBeat"] >= 4] == [n for n in before["notes"] if n["startBeat"] >= 4]
            return {"midiReferenceDeviationBeats": actual, "randomBaselineBeats": baseline, "kickOnsetRatio": ratio}

    check("host_midi_groove_and_kick_follow", references)

    def audio_reference():
        site.addsitedir(str(ROOT / ".tools/python"))
        import numpy as np
        import wave
        with player_host(args.exe) as h:
            rate = 48000
            audio = np.zeros(rate * 4, dtype=np.float32)
            onsets = [i * .25 + (.04 if i % 2 else 0) for i in range(16)]
            pulse = np.sin(np.arange(900) * 2 * np.pi * 1700 / rate) * np.exp(-np.arange(900) / 150) * .6
            for at in onsets:
                first = round(at * rate)
                audio[first:first + len(pulse)] += pulse[:len(audio) - first]
            path = h.workspace / "groove.wav"
            with wave.open(str(path), "wb") as writer:
                writer.setparams((1, 2, rate, 0, "NONE", "not compressed"))
                writer.writeframes((audio * 32767).astype("<i2").tobytes())
            track = h.edit("track.add", {"kind": "audio", "name": "Audio groove"})["trackId"]
            h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": 0})
            p = h.edit("players.create", {"kind": "drummer", "grooveTrackId": track, "humanize": 0, "lengthBeats": 8, "complexity": .4})
            events = [n for n in clip_state(h, p["clipId"])["notes"] if n["pitch"] == 42]
            error = statistics.mean(min(abs(n["startBeat"] / 2 - onset) for onset in onsets) for n in events)
            baseline = statistics.mean(abs(random.Random(i).uniform(-.0625, .0625) - (.04 if i % 2 else 0)) for i in range(16))
            assert error < .5 * baseline, (error, baseline)
            return {"audioReferenceMeanSeconds": error, "randomBaselineSeconds": baseline, "ratio": error / baseline}

    check("host_audio_groove_follow", audio_reference)

    def freeze_and_stems():
        from test_pdc import offline
        from test_stems import float_wav
        with player_host(args.exe) as h:
            # FourOscPlugin randomizes oscillator start phase via wall-clock juce::Random on each note-on;
            # verify sample-exact freeze equivalence on deterministic afm_drum_machine, plus freeze/unfreeze
            # and stem audibility across all three player roles (drummer, bass, keyboard).
            d = h.edit("players.create", {"kind": "drummer", "lengthBeats": 8, "humanize": 0})
            original_drummer = clip_state(h, d["clipId"])
            baseline = offline(h, 0, 8)
            assert max(abs(value) for value in baseline[0]) > .001
            job = h.edit("track.freeze", {"trackId": d["trackId"], "mode": "instrument"})
            frozen = wait_for_job(h.client, job["jobId"])
            assert frozen["ok"], frozen
            assert h.track(d["trackId"])["frozen"]
            assert any(entry.get("frozen") for entry in h.read("players.list")["players"])
            frozen_audio = offline(h, 0, 8)
            delta = max(abs(a - b) for before, after in zip(baseline, frozen_audio) for a, b in zip(before, after))
            assert delta <= 2e-6, delta
            h.edit("track.unfreeze", {"trackId": d["trackId"]})
            assert clip_state(h, d["clipId"]) == original_drummer
            b = h.edit("players.create", {"kind": "bass", "lengthBeats": 8, "humanize": 0})
            k = h.edit("players.create", {"kind": "keyboard", "lengthBeats": 8, "humanize": 0})
            original = clip_state(h, k["clipId"])
            k_frozen = wait_for_job(h.client, h.edit("track.freeze", {"trackId": k["trackId"], "mode": "instrument"})["jobId"])
            assert k_frozen["ok"] and h.track(k["trackId"])["frozen"]
            assert any(entry.get("frozen") and entry["clipId"] == k["clipId"] for entry in h.read("players.list")["players"])
            h.edit("track.unfreeze", {"trackId": k["trackId"]})
            assert clip_state(h, k["clipId"]) == original
            job = h.edit("render.stems", {"mode": "tracks", "trackIds": [d["trackId"], b["trackId"], k["trackId"]],
                                          "startBeat": 0, "endBeat": 8, "format": "wav", "bitDepth": 32, "sampleRate": 48000})
            stems = wait_for_job(h.client, job["jobId"])
            assert stems["ok"] and len(stems["files"]) == 3 and stems["frames"] == 192000, stems
            for stem_file in stems["files"]:
                rate, audio = float_wav(stem_file["path"])
                assert rate == 48000 and max(abs(value) for value in audio) > .001
            return {"freezeMaximumSampleDelta": delta, "stemFrames": stems["frames"], "nativeInstrumentsAudible": True}

    check("host_freeze_and_stem_export", freeze_and_stems)

    def production_ui():
        import base64
        from test_builtin_production_ui import production_host
        workspace = None
        with production_host(args.exe, "ai-players", harness="../ui/tests/ai-players-harness.ts") as (h, config, result, ready, done, assets):
            workspace = h.workspace
            assert done.wait(180), ("Production player UI timed out", str(workspace))
            assert result.get("ok"), result
            details = dict(result)
            png = details.pop("arrangerPng", None)
            if png:
                path = ROOT / ".runtime/ai-players-ui-arranger.png"
                path.write_bytes(base64.b64decode(png.split(",", 1)[1]))
                details["arrangerImage"] = str(path)
            details["assetCount"] = len(assets)
        assert workspace.resolve().is_relative_to((ROOT / ".runtime").resolve())
        shutil.rmtree(workspace)
        return details

    if not args.skip_webview:
        check("production_ui", production_ui)

    def ui_suites():
        results = {}
        for path in sorted((ROOT / "ui/tests").glob("*.mjs")):
            command = ["node", str(path)]
            result = subprocess.run(command, cwd=ROOT, capture_output=True)
            log = ROOT / ".runtime" / f"ai-players-{args.stage}-ui-{path.stem}.log"
            log.write_bytes(result.stdout + result.stderr)
            results[path.stem] = {"exitCode": result.returncode, "log": str(log)}
            assert result.returncode == 0, results
        return results

    check("ui_suites", ui_suites)


def demo_checks(args, check):
    from integration import wait_for_job
    from test_stems import float_wav

    def demo_renders():
        tempos = {
            "pop": 118, "rock": 126, "rnb": 92, "lofi": 82,
            "electronic": 128, "jazz": 112, "funk": 108, "bossa": 132,
        }
        textures = {
            "pop": "block", "rock": "block", "rnb": "syncopated", "lofi": "arpeggio",
            "electronic": "arpeggio", "jazz": "syncopated", "funk": "syncopated", "bossa": "syncopated",
        }
        chords = [
            {"startBeat": 0, "endBeat": 4, "root": 0, "quality": "major7"},
            {"startBeat": 4, "endBeat": 8, "root": 9, "quality": "minor7"},
            {"startBeat": 8, "endBeat": 12, "root": 2, "quality": "minor7"},
            {"startBeat": 12, "endBeat": 16, "root": 7, "quality": "dominant7"},
            {"startBeat": 16, "endBeat": 20, "root": 4, "quality": "minor7"},
            {"startBeat": 20, "endBeat": 24, "root": 9, "quality": "dominant7"},
            {"startBeat": 24, "endBeat": 28, "root": 2, "quality": "minor7"},
            {"startBeat": 28, "endBeat": 32, "root": 7, "quality": "dominant7"},
        ]
        demo_dir = ROOT / ".runtime/ai-players-demos"
        demo_dir.mkdir(parents=True, exist_ok=True)
        entries = []
        with player_host(args.exe) as h:
            h.edit("harmony.replace", {"chords": chords})
            h.edit("marker.set", {"name": "Verse", "startBeat": 0, "endBeat": 16})
            h.edit("marker.set", {"name": "Chorus", "startBeat": 16, "endBeat": 32})
            for index, style in enumerate(STYLES):
                bpm = tempos[style]
                h.edit("tempo.set", {"bpm": bpm})
                drummer = h.edit("players.create", {
                    "kind": "drummer", "style": style, "lengthBeats": 32,
                    "complexity": .58, "energy": .68, "fill": .65, "seed": 20261113 + index * 17,
                })
                bass = h.edit("players.create", {
                    "kind": "bass", "style": style, "lengthBeats": 32,
                    "complexity": .55, "energy": .66, "followKick": True,
                    "kickTrackId": drummer["trackId"], "seed": 20261114 + index * 17,
                })
                keyboard = h.edit("players.create", {
                    "kind": "keyboard", "style": style, "lengthBeats": 32,
                    "complexity": .56, "energy": .64, "texture": textures[style],
                    "seed": 20261115 + index * 17,
                })
                created = {"drummer": drummer, "bass": bass, "keyboard": keyboard}
                job = h.edit("render.stems", {
                    "mode": "tracks",
                    "trackIds": [created[kind]["trackId"] for kind in KINDS],
                    "startBeat": 0, "endBeat": 32, "format": "wav", "bitDepth": 32, "sampleRate": 48000,
                })
                stems = wait_for_job(h.client, job["jobId"])
                assert stems["ok"] and len(stems["files"]) == 3 and stems["frames"] > 0, (style, stems)
                by_track = {item["trackId"]: Path(item["path"]) for item in stems["files"]}
                for kind in KINDS:
                    player = created[kind]
                    clip = clip_state(h, player["clipId"])
                    source_wav = by_track[player["trackId"]]
                    target_wav = demo_dir / f"{style}-{kind}.wav"
                    shutil.copy2(source_wav, target_wav)
                    rate, samples = float_wav(target_wav)
                    assert rate == 48000 and len(samples) > 0, (style, kind, rate, len(samples))
                    frames = stems["frames"]
                    peak = max(abs(sample) for sample in samples)
                    rms = math.sqrt(sum(sample * sample for sample in samples) / len(samples))
                    assert len(clip["notes"]) > 0, (style, kind)
                    assert peak > .01 and rms > .0005, (style, kind, peak, rms)
                    entries.append({
                        "style": style,
                        "kind": kind,
                        "bpm": bpm,
                        "path": str(target_wav),
                        "frames": frames,
                        "sampleRate": rate,
                        "peak": round(peak, 6),
                        "rms": round(rms, 6),
                        "sha256": fingerprint(target_wav),
                        "noteCount": len(clip["notes"]),
                        "notes": clip["notes"],
                    })
                for kind in KINDS:
                    h.edit("track.delete", {"trackId": created[kind]["trackId"]})
        assert len(entries) == len(STYLES) * len(KINDS) == 24
        manifest_path = demo_dir / "manifest.json"
        write_report(manifest_path, {"count": len(entries), "demos": entries})
        return {
            "count": len(entries),
            "manifest": str(manifest_path),
            "minPeak": min(item["peak"] for item in entries),
            "maxPeak": max(item["peak"] for item in entries),
            "totalNotes": sum(item["noteCount"] for item in entries),
        }

    check("demo_renders", demo_renders)

    def mcp_tools():
        result = subprocess.run(
            [sys.executable, "-m", "unittest", "discover", "-s", "ai", "-p", "test_*.py", "-v"],
            cwd=ROOT, capture_output=True, text=True, encoding="utf8", errors="replace",
        )
        log = ROOT / ".runtime/ai-players-mcp-tests.log"
        log.write_text(result.stdout + result.stderr, encoding="utf8")
        assert result.returncode == 0, log.read_text(encoding="utf8")[-2000:]
        with player_host(args.exe) as h:
            sys.path.insert(0, str(ROOT / "ai"))
            import mcp_server
            previous_client = mcp_server.host
            mcp_server.host = h.client
            try:
                created = mcp_server.create_player("bass", style="funk", length_beats=16, low="E1", high="G3", humanize=0)
                clip_id = created["result"]["clipId"]
                listed = mcp_server.list_players()
                assert any(item["clipId"] == clip_id and item["style"] == "funk" for item in listed["players"])
                summary = mcp_server.get_project()
                clip_summaries = [clip for track in summary["tracks"] for clip in track["clips"] if clip["id"] == clip_id]
                assert clip_summaries and clip_summaries[0]["player"]["kind"] == "bass"
                mcp_server.set_player(clip_id, complexity=.75, energy=.8)
                mcp_server.regenerate_player(clip_id)
                mcp_server.convert_player_to_midi(clip_id)
                assert not any(item["clipId"] == clip_id for item in mcp_server.list_players()["players"])
                mcp_server.generate_player_clip(clip_id, "bass", style="jazz", humanize=0)
                assert len(clip_state(h, clip_id)["notes"]) > 0
            finally:
                mcp_server.host = previous_client
        return {"unitTestLog": str(log), "liveBridgeVerified": True}

    check("mcp_tools", mcp_tools)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stage", choices=("A", "B", "C"), default="A")
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--engine-exe", type=Path, default=ROOT / "build/AFMAiPlayersTest_artefacts/Release/AFMAiPlayersTest.exe")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/ai-players.json")
    parser.add_argument("--skip-webview", action="store_true",
                        help="Skip embedded WebView2 check in isolated desktop environments where Explorer de-elevation crosses Win32 desktops")
    args = parser.parse_args()
    report = json.loads(args.report.read_text(encoding="utf8")) if args.report.exists() else {}
    phase = {"started": time.time(), "cases": {}, "engineSha256": fingerprint(args.engine_exe),
             "model": {"neuralNetwork": False, "license": "project rule-based implementation"}}
    if args.stage in ("B", "C"):
        phase["executableSha256"] = fingerprint(args.exe)
        phase["webviewSkipped"] = bool(args.skip_webview)
    phase["command"] = sys.argv
    report["stage" + args.stage] = phase

    def check(name, test):
        started = time.perf_counter()
        try:
            details = test()
            phase["cases"][name] = {"passed": True, "seconds": time.perf_counter() - started, "metrics": details}
            print(f"PASS {name}", flush=True)
        except Exception as error:
            phase["cases"][name] = {"passed": False, "seconds": time.perf_counter() - started,
                                     "error": repr(error), "traceback": traceback.format_exc()}
            raise
        finally:
            write_report(args.report, report)

    try:
        with engine_fixture(args.engine_exe) as call:
            engine_checks(call, check)
        if args.stage in ("B", "C"):
            host_checks(args, check)
        if args.stage == "C":
            demo_checks(args, check)
        phase["passed"] = True
    except Exception:
        phase["passed"] = False
        traceback.print_exc()
    finally:
        phase["finished"] = time.time()
        phase["passedCases"] = sum(case["passed"] for case in phase["cases"].values())
        phase["failedCases"] = sum(not case["passed"] for case in phase["cases"].values())
        write_report(args.report, report)
    return 0 if phase["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
