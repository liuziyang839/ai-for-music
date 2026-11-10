"""ASIO enumeration, bounded hardware open, recording routes and WASAPI recovery.

Uses private workspaces/settings and never closes another application. Driver
latency is recorded separately from a physical analogue loopback measurement.
"""
import json
from pathlib import Path
import time

from test_audio_devices import history, user_settings_fingerprint
from test_v3 import ROOT, native_host, pcm


def run(report):
    protected = user_settings_fingerprint()
    with native_host(ROOT / "app/AIForMusic.exe") as headless:
        before = history(headless)
        panel = headless.client.request("audio.control_panel")
        assert not panel["ok"] and "No audio device" in panel["error"]
        assert history(headless) == before
    with native_host(ROOT / "app/AIForMusic.exe", audio_devices=True) as host:
        report["workspace"] = str(host.workspace)
        devices = host.read("audio.devices")
        asio = next(t for t in devices["types"] if t["name"] == "ASIO")
        report["asio_drivers"] = asio["outputs"]
        assert asio["outputs"] == asio["inputs"]
        previous = history(host)
        invalid = host.client.request("audio.set", {"type": "ASIO", "output": "AFM nonexistent driver"})
        assert not invalid["ok"] and "not found" in invalid["error"]
        assert history(host) == previous
        yamaha = next((name for name in asio["outputs"] if "Yamaha Steinberg" in name), None)
        if yamaha is None:
            report["hardware"] = {"status": "unavailable", "reason": "Yamaha Steinberg USB ASIO is not installed"}
        else:
            started = time.monotonic()
            opened = host.client.request("audio.set", {"type": "ASIO", "output": yamaha, "input": yamaha})
            report["open_seconds"] = round(time.monotonic() - started, 3)
            assert report["open_seconds"] < 20, opened
            if not opened["ok"]:
                assert "ASIO" in opened["error"] and "WASAPI" in opened["error"]
                assert history(host) == previous
                report["hardware"] = {"status": "unavailable", "reason": opened["error"]}
            else:
                current = opened["result"]
                assert current["type"] == "ASIO" and current["input"] == yamaha
                assert history(host) == previous
                sizes = current["availableBufferSizes"]
                rate = 48000 if 48000 in current["availableSampleRates"] else current["sampleRate"]
                size = next((value for value in (128, 256, 512) if value in sizes), current["bufferSize"])
                current = host.read("audio.set", {"sampleRate": rate, "bufferSize": size})
                assert current["bufferSize"] == size and current["sampleRate"] == rate
                assert host.read("audio.test_tone", {"seconds": .3})["played"]
                time.sleep(.4)
                synth = host.edit("track.add", {"kind": "instrument", "name": "ASIO project playback"})["trackId"]
                host.edit("plugin.builtin", {"trackId": synth, "type": "4osc"})
                host.edit("track.gain", {"trackId": synth, "db": -24})
                host.edit("midi.add", {"trackId": synth, "startBeat": 0, "lengthBeats": 8,
                    "notes": [{"pitch": 69, "startBeat": 0, "lengthBeats": 4, "velocity": 60}]})
                time.sleep(.4)
                host.edit("transport.play")
                time.sleep(.7)
                state = host.read()
                assert state["playing"] and state["positionSeconds"] > .2
                host.edit("transport.stop")
                inputs = {tuple(i["channels"]): i["id"] for i in host.read()["inputs"] if i["type"] == "audio"}
                assert {(1,), (2,), (1, 2)} <= set(inputs), inputs
                tracks = {}
                for route in ((1,), (2,), (1, 2)):
                    track = host.edit("track.add", {"kind": "audio", "name": "ASIO input " + str(route)})["trackId"]
                    host.edit("track.gain", {"trackId": track, "db": -60})
                    host.edit("track.input", {"trackId": track, "inputId": inputs[route]})
                    host.edit("track.arm", {"trackId": track, "enabled": True})
                    tracks[track] = route
                host.edit("transport.seek", {"seconds": 0})
                host.edit("transport.record")
                time.sleep(1.7)
                assert host.read()["recording"]
                forbidden = host.client.request("audio.set", {"type": "Windows Audio"})
                assert not forbidden["ok"] and "recording" in forbidden["error"]
                host.edit("transport.stop")
                recordings = []
                for track, route in tracks.items():
                    clips = host.track(track)["clips"]
                    assert len(clips) == 1 and Path(clips[0]["file"]).exists(), clips
                    actual_rate, samples = pcm(clips[0]["file"])
                    assert actual_rate == rate and len(samples) == len(route)
                    assert len(samples[0]) > rate
                    recordings.append({"route": list(route), "path": clips[0]["file"], "frames": len(samples[0]),
                                       "peak": max(abs(v) for channel in samples for v in channel)})
                    host.edit("track.arm", {"trackId": track, "enabled": False})
                report["hardware"] = {"status": "opened_and_recorded", "setup": current,
                    "driver_reported_round_trip_ms": current["inputLatencyMs"] + current["outputLatencyMs"],
                    "recordings": recordings, "test_tone_started": True, "project_playback_advanced": True,
                    "physical_loopback_ms": None,
                    "physical_loopback_reason": "No confirmed output-to-input loopback cable or loopback signal; driver latency is not an analogue round-trip measurement. Audibility was not verified by a human."}
        fallback = host.client.request("audio.set", {"type": "Windows Audio"})
        assert fallback["ok"], fallback
        assert fallback["result"]["type"] == "Windows Audio"
        report["wasapi_fallback"] = fallback["result"]
        assert host.read("audio.test_tone", {"seconds": .2})["played"]
        assert not list((host.workspace / ".runtime").glob("asio-probe-*"))
    assert protected == user_settings_fingerprint(), "User engine preferences changed"
    report["user_settings_unchanged"] = True
    report["unplug_test"] = "Not performed: requires physically disconnecting the user's interface"
    report["driver_control_panel"] = "Entry point implemented; interactive adjustment not automated (no desktop operation)"


def main():
    report = {"ok": False}
    try:
        run(report)
        report["ok"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        (ROOT / ".runtime/asio-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
