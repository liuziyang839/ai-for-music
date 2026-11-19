"""Sequential real-plugin isolation acceptance using private hosted audio devices.

This script never opens plugin editors or physical audio devices. Existing
projects/settings are read only; templates and the complete Ildaeil Synth bundle
are copied into a fresh DEV .runtime workspace. Silence without a known usable
patch is reported as not_verified, never as compatibility success.
"""
from __future__ import annotations

import argparse
import copy
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import struct
import time
import traceback
import uuid
import wave
import xml.etree.ElementTree as ET

from integration import wait_for_job
from test_stems import float_wav
from test_v3 import ROOT, native_host, wait_until

REPORT = ROOT / ".runtime/isolation-phase1-real-plugins.json"
QA = ROOT.parent / "AIForMusic-QA-20261108/AI for Music"
COMMON = Path("C:/Program Files/Common Files/VST3")
PROJECT_COPY = ROOT / ".runtime/sync-project-ui-4458b1f6/Projects/Project-4-01/session.tracktionedit"
NEXUS_TEMPLATE = QA / "Projects/Untitled-f2d30d8b/session.tracktionedit"
ILDAEIL_BUNDLE = QA / "Plugins/Ildaeil-1.3/Ildaeil-Synth.vst3"
AGML_DLL = Path("C:/Program Files/Steinberg/VSTPlugins/AGML2.dll")
KONTAKT_NKI = Path("F:/CHAJIAN1/KANGTAIKE/Evolution Rock Standard/Instruments/Evolution Rock Standard.nki")
OMNI_MULTI = Path("G:/STEAM/Omnisphere/Defaults/default multi.mlt_omn")
CASES = {
    "serum": ("Serum", COMMON / "Serum.vst3", True),
    "proq": ("FabFilter Pro-Q 3", COMMON / "FabFilter/FabFilter Pro-Q 3.vst3", False),
    "kontakt": ("Kontakt", COMMON / "Kontakt.vst3", True),
    "omnisphere": ("Omnisphere", COMMON / "Omnisphere.vst3", True),
    "nexus": ("Nexus", COMMON / "Nexus.vst3", True),
    "ildaeil": ("Ildaeil-Synth", ILDAEIL_BUNDLE, True),
}
READ_METHODS = {"session.get", "plugins.list", "plugin.parameters", "plugin.isolation.status", "jobs.get"}
BASE64_NS = "urn:afm-acceptance-base64"
ET.register_namespace("base64", BASE64_NS)


class BusyRetryReads:
    """Bounded old-host maintenance retry; never replay a mutating command."""
    def __init__(self, client):
        self.client = client
        self.retries = {}

    def __getattr__(self, name):
        return getattr(self.client, name)

    def call(self, method, *args, **kwargs):
        deadline = time.monotonic() + 10
        while True:
            try:
                return self.client.call(method, *args, **kwargs)
            except RuntimeError as error:
                if method not in READ_METHODS or "Session is busy with another request" not in str(error) or time.monotonic() >= deadline:
                    raise
                self.retries[method] = self.retries.get(method, 0) + 1
                time.sleep(0.1)


def utc_now():
    return datetime.now(timezone.utc).isoformat()


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def publish(report, path=REPORT):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    temporary.replace(path)


def parse_edit_xml(text):
    # JUCE saves binary attributes as base64:name without an xmlns declaration.
    # ElementTree needs the declaration; retain the prefix on serialization.
    if "base64:" in text and "xmlns:base64=" not in text:
        text = re.sub(r"<EDIT(?=\s|>)", f'<EDIT xmlns:base64="{BASE64_NS}"', text, count=1)
    return ET.fromstring(text)


def read_edit(path):
    return parse_edit_xml(Path(path).read_text(encoding="utf-8-sig"))


def private_path(host, path):
    resolved = Path(path).resolve()
    if not resolved.is_relative_to(host.workspace.resolve()):
        raise AssertionError(f"Refusing to write outside private workspace: {resolved}")
    return resolved


def instance(host, instance_id):
    session = host.read()
    for track in [session["master"], *session["tracks"]]:
        for plugin in track["plugins"]:
            if plugin["id"] == instance_id:
                return plugin
    raise AssertionError("Plugin disappeared: " + instance_id)


def isolation(host, instance_id):
    return host.read("plugin.isolation.status", {"instanceId": instance_id})


def wait_running(host, instance_id, timeout=60, mode_name="per_instance"):
    def ready():
        plugin = instance(host, instance_id)
        status = isolation(host, instance_id)
        if status.get("status") in ("crashed", "unresponsive"):
            raise RuntimeError(json.dumps({"isolation": status, "error": plugin.get("error")}, ensure_ascii=False))
        return plugin.get("ready") and status.get("mode") == mode_name and status.get("status") == "running"
    wait_until(ready, f"Plugin did not become ready in {mode_name} mode", timeout=timeout)
    return isolation(host, instance_id)


def parameter_values(host, instance_id):
    return host.read("plugin.parameters", {"instanceId": instance_id})


def parameter_key(name):
    return re.sub(r"[^a-z0-9]", "", name.lower())


def change_parameter(host, instance_id, name, value, *, required=True):
    parameter = next((p for p in parameter_values(host, instance_id)
                      if parameter_key(p["name"]) == parameter_key(name)), None)
    if parameter is None:
        if required:
            raise AssertionError("Required native parameter unavailable: " + name)
        return None
    host.edit("plugin.parameter_set", {"instanceId": instance_id, "parameterId": parameter["id"], "normalized": value})
    return {"id": parameter["id"], "name": parameter["name"], "normalized": value}


def parameter_continuity(before, after):
    old = {p["id"]: p for p in before}
    new = {p["id"]: p for p in after}
    missing = sorted(set(old) - set(new))
    changes = [{"id": key, "name": old[key]["name"], "before": old[key]["normalized"],
                "after": new[key]["normalized"], "delta": abs(old[key]["normalized"] - new[key]["normalized"])}
               for key in old.keys() & new.keys()
               if abs(old[key]["normalized"] - new[key]["normalized"]) > 0.0002]
    return {"sameIds": set(old) == set(new), "missingIds": missing, "changedCount": len(changes),
            "largestChanges": sorted(changes, key=lambda item: item["delta"], reverse=True)[:12],
            "persisted": set(old) == set(new) and not changes}


def scan(host, path, name):
    result = wait_for_job(host.client, host.edit("plugins.scan", {"path": str(path.resolve())})["jobId"], timeout=110)
    matches = [p for p in host.read("plugins.list") if p["name"] == name]
    if not matches:
        raise RuntimeError("Scan did not register requested plugin: " + json.dumps(result, ensure_ascii=False))
    return matches[0]


def source_file(path):
    second = b"".join(struct.pack("<hh", round(0.12 * 32767 * math.sin(i * 2 * math.pi * 220 / 48000)),
                                 round(0.10 * 32767 * math.sin(i * 2 * math.pi * 330 / 48000))) for i in range(48000))
    with wave.open(str(path), "wb") as writer:
        writer.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        writer.writeframes(second * 8)


def audio_measurement(host):
    result = wait_for_job(host.client, host.edit("render.start", {
        "startBeat": 0, "endBeat": 8, "format": "wav", "sampleRate": 48000, "bitDepth": 32})["jobId"], timeout=310)
    rate, samples = float_wav(result["path"])
    if not samples or not all(math.isfinite(value) for value in samples):
        raise AssertionError("Rendered audio is empty or non-finite")
    rms = math.sqrt(sum(value * value for value in samples) / len(samples))
    return {"path": result["path"], "sampleRate": rate, "samples": len(samples),
            "rms": rms, "peak": max(abs(value) for value in samples),
            "sha256": sha256(result["path"]), "audibleSignal": rms > 0.0001}


def warm(host, instance_id):
    host.edit("transport.seek", {"beat": 0})
    start = host.metrics().get("frames", 0)
    host.edit("transport.play")
    try:
        deadline = time.monotonic() + 12
        while host.metrics().get("frames", 0) < start + 48000 * 3:
            status = isolation(host, instance_id)
            if status.get("status") != "running":
                raise RuntimeError("Real-time isolated processing failed: " + json.dumps(status, ensure_ascii=False))
            if time.monotonic() >= deadline:
                raise TimeoutError("Private hosted audio clock did not advance three seconds")
            time.sleep(0.1)
    finally:
        host.edit("transport.stop")
    host.edit("transport.seek", {"beat": 0})
    return {"hostedFrames": host.metrics().get("frames", 0) - start, "isolation": isolation(host, instance_id)}


def midi_notes():
    return [{"pitch": pitch, "startBeat": index * 2, "lengthBeats": 1.8, "velocity": 96}
            for index, pitch in enumerate((57, 60, 64, 69))]


def add_midi(host, track_id, notes=None):
    host.edit("midi.add", {"trackId": track_id, "startBeat": 0, "lengthBeats": 8,
                          "midiChannel": 1, "notes": midi_notes() if notes is None else notes})


def dropfiles_payload(path, x, y):
    # Win32 DROPFILES: pFiles, POINT, fNC=False, fWide=True, then UTF-16 MULTI_SZ.
    return struct.pack("<IiiII", 20, x, y, 0, 1) + (str(path) + "\0\0").encode("utf-16le")


def registered_kontakt_drop(host, instance_id):
    """One opt-in legacy file drop; no clicks, forced registration or OLE hacks.

    Kontakt documents NKI rack loading but not a WM_DROPFILES API. An existing
    native WS_EX_ACCEPTFILES target is therefore required, and delivery is not
    treated as success: actual MIDI/WAV evidence must establish loaded sound.
    """
    import ctypes
    from ctypes import wintypes
    evidence = {"attempted": False, "delivered": False, "file": str(KONTAKT_NKI),
                "sourceFileModified": False, "method": "One WM_DROPFILES to an already registered native child HWND"}
    if not KONTAKT_NKI.is_file():
        evidence["reason"] = "Existing NKI candidate is missing"
        return evidence
    if not hasattr(ctypes, "WinDLL"):
        evidence["reason"] = "Registered-drop probe is Windows-only"
        return evidence
    status = isolation(host, instance_id)
    pid = status.get("pid", 0)
    if status.get("mode") != "per_instance" or status.get("status") != "running" or not pid:
        evidence["reason"] = "No running private Kontakt child PID"
        return evidence
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user32.EnumChildWindows.argtypes = [wintypes.HWND, callback_type, wintypes.LPARAM]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    get_style = user32.GetWindowLongPtrW if ctypes.sizeof(ctypes.c_void_p) == 8 else user32.GetWindowLongW
    get_style.argtypes = [wintypes.HWND, ctypes.c_int]
    get_style.restype = ctypes.c_ssize_t
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user32.PostMessageW.restype = wintypes.BOOL
    kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
    kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
    kernel32.GlobalLock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalLock.restype = ctypes.c_void_p
    kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.restype = wintypes.HGLOBAL
    opened = False
    try:
        host.edit("plugin.editor", {"instanceId": instance_id, "open": True})
        opened = True
        wait_until(lambda: isolation(host, instance_id).get("editorOpen"), "Private Kontakt editor did not open", timeout=6)
        windows = {}
        roots = []

        @callback_type
        def inspect(hwnd, _):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value != pid or not user32.IsWindowVisible(hwnd):
                return True
            cls = ctypes.create_unicode_buffer(256)
            title = ctypes.create_unicode_buffer(512)
            user32.GetClassNameW(hwnd, cls, len(cls))
            user32.GetWindowTextW(hwnd, title, len(title))
            windows[int(hwnd)] = {"hwnd": int(hwnd), "class": cls.value, "title": title.value,
                                  "acceptsLegacyFiles": bool(get_style(hwnd, -20) & 0x10)}
            return True

        @callback_type
        def inspect_root(hwnd, _):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == pid:
                roots.append(hwnd)
                inspect(hwnd, 0)
            return True

        user32.EnumWindows(inspect_root, 0)
        for root in roots:
            user32.EnumChildWindows(root, inspect, 0)
        evidence["pid"] = pid
        evidence["windows"] = list(windows.values())
        # Do not send a plugin file to the JUCE hosting frame. Require a clear
        # Kontakt/Native Instruments window which registered acceptance itself.
        candidates = [w for w in windows.values() if w["acceptsLegacyFiles"]
                      and not w["class"].lower().startswith("juce")
                      and ("kontakt" in (w["class"] + " " + w["title"]).lower()
                           or w["class"].lower().startswith("ni")
                           or "native instruments" in w["class"].lower())]
        if len(candidates) != 1:
            evidence["reason"] = f"No unambiguous already-registered native Kontakt drop target ({len(candidates)} candidates)"
            return evidence
        target = candidates[0]
        current = isolation(host, instance_id)
        if current.get("pid") != pid or current.get("status") != "running":
            evidence["reason"] = "Private child changed or faulted before delivery; no drop sent"
            return evidence
        rectangle = wintypes.RECT()
        if not user32.GetClientRect(target["hwnd"], ctypes.byref(rectangle)) or rectangle.right < 100 or rectangle.bottom < 100:
            evidence["reason"] = "Native target has no usable client rectangle"
            return evidence
        # NI documents the blank rack on the right as the instrument target.
        # These are drop metadata coordinates, not mouse or keyboard input.
        x, y = rectangle.right * 3 // 4, rectangle.bottom // 2
        payload = dropfiles_payload(KONTAKT_NKI.resolve(), x, y)
        allocation = kernel32.GlobalAlloc(0x42, len(payload))  # GMEM_MOVEABLE|ZEROINIT
        if not allocation:
            raise ctypes.WinError(ctypes.get_last_error())
        pointer = kernel32.GlobalLock(allocation)
        if not pointer:
            kernel32.GlobalFree(allocation)
            raise ctypes.WinError(ctypes.get_last_error())
        ctypes.memmove(pointer, payload, len(payload))
        kernel32.GlobalUnlock(allocation)
        evidence.update(attempted=True, target=target, dropPoint={"x": x, "y": y}, nkiSha256=sha256(KONTAKT_NKI))
        if not user32.PostMessageW(target["hwnd"], 0x233, int(allocation), 0):
            kernel32.GlobalFree(allocation)
            raise ctypes.WinError(ctypes.get_last_error())
        # On delivery ownership transfers to the receiver's DragFinish. There
        # is exactly one small allocation and no repeated synthetic drop loop.
        evidence["delivered"] = True
        evidence["reason"] = "File-drop message queued; patch loading remains unverified until actual audio is measured"
        return evidence
    except Exception as error:
        evidence["error"] = f"{type(error).__name__}: {error}"
        return evidence
    finally:
        if opened:
            try:
                host.edit("plugin.editor", {"instanceId": instance_id, "open": False})
                wait_until(lambda: not isolation(host, instance_id).get("editorOpen"), "Private Kontakt editor did not close", timeout=6)
                evidence["editorClosed"] = True
            except Exception as error:
                evidence["editorClosed"] = False
                evidence["closeError"] = f"{type(error).__name__}: {error}"


def source_template(path, plugin_name, source_id):
    tree = read_edit(path)
    for track in tree.findall(".//TRACK"):
        plugin = next((p for p in track.findall("PLUGIN") if p.get("name") == plugin_name
                       and p.get("id") == source_id), None)
        if plugin is not None:
            clip = track.find("MIDICLIP")
            if clip is None:
                raise AssertionError("Template has no MIDI clip")
            notes = [{"pitch": int(n.get("p")), "startBeat": float(n.get("b", 0)),
                      "lengthBeats": float(n.get("l")), "velocity": int(n.get("v", 96))}
                     for n in clip.findall(".//NOTE")
                     if float(n.get("b", 0)) < 8]
            if not notes or not plugin.get("state"):
                raise AssertionError("Template requires both native state and MIDI notes")
            return plugin, notes
    raise AssertionError(f"Template plugin {plugin_name}/{source_id} not found in {path}")


def juce_block(encoded):
    """Decode JUCE MemoryBlock's little-bit-order encoding (not RFC base64)."""
    length, payload = encoded.split(".", 1)
    size = int(length)
    if size < 0 or size > 64 * 1024 * 1024:
        raise ValueError("Invalid saved state length")
    alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    output = bytearray(size)
    for index, character in enumerate(payload):
        value = alphabet.index(character)
        bit = index * 6
        offset, shift = divmod(bit, 8)
        if offset < size:
            output[offset] |= (value << shift) & 255
        if shift > 2 and offset + 1 < size:
            output[offset + 1] |= value >> (8 - shift)
    return bytes(output)


def component_state(encoded):
    block = juce_block(encoded)
    if block.startswith(b"VC2!"):
        # JUCE's binary-XML wrapper: magic, 32-bit length, XML, terminator.
        wrapper = ET.fromstring(block[8:].rstrip(b"\0"))
        component = wrapper.findtext("IComponent")
        if component:
            block = juce_block(component)
    evidence = {"componentStateBytes": len(block), "componentStateSha256": hashlib.sha256(block).hexdigest()}
    if block.startswith(b"__dpf_state_begin__\0project\0"):
        start = block.find(b"<?xml")
        end = block.find(b"</CARLA-PROJECT>")
        if start >= 0 and end >= start:
            project = ET.fromstring(block[start:end + len(b"</CARLA-PROJECT>")])
            plugins = project.findall("Plugin")
            evidence["nestedPluginCount"] = len(plugins)
            evidence["nestedPluginNames"] = [plugin.findtext("Info/Name") for plugin in plugins[:8]]
    return evidence


def load_template(host, description, path, source_id, record, mode_name="per_instance"):
    """Use a host-created shell, injecting only genuine saved vendor state.

    This avoids loading the multi-track source project or opening its original
    files. The initially-created processor already uses the requested mode.
    """
    source_plugin, notes = source_template(path, description["name"], source_id)
    record["sourceComponentState"] = component_state(source_plugin.get("state"))
    loaded = host.edit("plugin.load", {"pluginId": description["id"], "newTrack": True,
                                        "isolationMode": mode_name})
    track_id, instance_id = loaded["trackId"], loaded["instanceId"]
    wait_running(host, instance_id, mode_name=mode_name)
    host.edit("project.save")
    manifest_path = private_path(host, host.read()["projectPath"])
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    shell = read_edit(manifest_path.parent / manifest.get("editFile", "session.tracktionedit"))
    replacement = copy.deepcopy(source_plugin)
    replacement.set("id", instance_id)
    replacement.set("filename", description["path"])
    replacement.set("name", description["name"])
    replacement.set("manufacturer", description["manufacturer"])
    replacement.attrib.pop("AFM_ISOLATION_ROUTING_MODE", None)
    replacement.set("AFM_ISOLATION_MODE", mode_name)
    replacement.set("enabled", "1")
    for key in list(replacement.attrib):
        if "window" in key.lower() or "editor" in key.lower():
            del replacement.attrib[key]
    target_track = next(t for t in shell.findall(".//TRACK") if t.get("id") == track_id)
    old = next(p for p in target_track.findall("PLUGIN") if p.get("id") == instance_id)
    index = list(target_track).index(old)
    target_track.remove(old)
    target_track.insert(index, replacement)
    # The shell is a new single-plugin project, with no source routing/assets.
    if len(shell.findall(".//TRACK")) != 1:
        raise AssertionError("Template shell unexpectedly contains unrelated tracks")
    host.edit("project.new")  # detach before writing any fixture data
    destination = private_path(host, host.workspace / "Fixtures" / description["name"])
    destination.mkdir(parents=True)
    manifest["id"] = uuid.uuid4().hex
    (destination / "project.aimusic").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    ET.ElementTree(shell).write(destination / manifest.get("editFile", "session.tracktionedit"), encoding="utf-8", xml_declaration=True)
    host.edit("project.open", {"path": str(destination / "project.aimusic")})
    wait_running(host, instance_id, mode_name=mode_name)
    add_midi(host, track_id, notes)
    record["fixture"] = {"source": str(path), "sourceSha256": sha256(path), "sourcePluginId": source_id,
                         "privateProject": str(destination / "project.aimusic"), "notes": len(notes),
                         "normalizedStartBeat": 0, "stateCopiedWithoutModification": True}
    return track_id, instance_id


def saved_state(host, instance_id):
    manifest = private_path(host, host.read()["projectPath"])
    metadata = json.loads(manifest.read_text(encoding="utf-8"))
    path = manifest.parent / metadata.get("editFile", "session.tracktionedit")
    plugin = next(p for p in read_edit(path).iter("PLUGIN") if p.get("id") == instance_id)
    state = plugin.get("state", "")
    evidence = component_state(state) if state else {"componentStateBytes": 0, "componentStateSha256": None}
    native = plugin.find("AFM_NATIVE_PARAMETERS")
    return {"project": str(manifest), "mode": plugin.get("AFM_ISOLATION_ROUTING_MODE", plugin.get("AFM_ISOLATION_MODE", "in_process")),
            "stateCharacters": len(state), "stateSha256": hashlib.sha256(state.encode()).hexdigest(),
            "nativeParameterCount": len(native) if native is not None else 0, **evidence}


def growth_summary(sizes):
    ratios = [after / max(before, 1) for before, after in zip(sizes, sizes[1:])]
    monotonic = bool(ratios) and all(after >= before for before, after in zip(sizes, sizes[1:]))
    increases = sum(after > before for before, after in zip(sizes, sizes[1:]))
    return {"componentStateBytes": sizes, "successiveGrowthFactors": ratios,
            "monotonicNondecreasing": monotonic,
            "persistentGrowth": monotonic and increases >= 2,
            "persistentMultiplicativeGrowth": len(ratios) >= 2 and all(ratio > 1.5 for ratio in ratios),
            "totalGrowthFactor": sizes[-1] / max(sizes[0], 1) if sizes else None}


def stopped_saves(host, instance_id, baseline, rounds=3, state_reader=saved_state):
    """Observe stopped saves without triggering extra reloads or replaying edits.

    Stop after excessive growth rather than deliberately accumulating hundreds
    of MiB of vendor state. A guarded/incomplete sequence is explicit evidence,
    not a successful three-round check.
    """
    report = {"requestedAdditionalSaves": rounds, "completedAdditionalSaves": 0,
              "states": [baseline], "errors": [], "componentByteLimit": 8 * 1024 * 1024,
              "growthFactorLimit": 32, "stoppedReason": None, "statesMayBeCached": False}
    for index in range(rounds):
        previous = report["states"][-1]["componentStateBytes"]
        if previous >= report["componentByteLimit"] or previous / max(baseline["componentStateBytes"], 1) >= 32:
            report["stoppedReason"] = "Observed state exceeded the bounded growth diagnostic limit; remaining saves skipped"
            break
        try:
            session = host.read()
            if session.get("playing") or session.get("recording"):
                raise AssertionError("Stopped-save observation requires stopped transport")
            host.edit("project.save")
            state = state_reader(host, instance_id)
            state["additionalSave"] = index + 1
            # A failed isolated child can still supply its coherent cache. Flat
            # cached bytes are not evidence that the plugin serialized afresh.
            if hasattr(host, "client"):
                state["processorStatusAfterSave"] = isolation(host, instance_id)
                if (state["processorStatusAfterSave"].get("status") != "running"
                    or state["processorStatusAfterSave"].get("crashCount", 0)):
                    report["statesMayBeCached"] = True
            report["states"].append(state)
            report["completedAdditionalSaves"] += 1
            if report["statesMayBeCached"]:
                report["stoppedReason"] = "Processor faulted; saved bytes may be fallback cache, remaining saves skipped"
                break
        except Exception as error:
            report["errors"].append(f"{type(error).__name__}: {error}")
            report["stoppedReason"] = "Stopped save failed; remaining saves skipped"
            break
    report.update(growth_summary([state["componentStateBytes"] for state in report["states"]]))
    report["allRequestedSavesCompleted"] = report["completedAdditionalSaves"] == rounds
    return report


def run_case(exe, key, record, *, mode_name="per_instance", kontakt_drop=False):
    name, installed, instrument = CASES[key]
    record.update(name=name, path=str(installed), version=None, modeRequested=mode_name,
                  status="not_verified", startedAt=utc_now(), stage="preflight")
    if not installed.exists():
        record["error"] = "Installed plugin file/bundle is missing"
        return
    if key == "nexus" and not NEXUS_TEMPLATE.exists():
        record["error"] = "Known native Nexus 4.5 template is missing"
        return
    if key == "ildaeil" and (not PROJECT_COPY.exists() or not AGML_DLL.exists()):
        record["error"] = "Ildaeil hosted state or nested AGML2 DLL is missing"
        return
    record["patchCandidates"] = ([str(KONTAKT_NKI)] if key == "kontakt" else
                                  [str(OMNI_MULTI)] if key == "omnisphere" else [])
    record["candidateFilesPresent"] = [Path(p).exists() for p in record["patchCandidates"]]
    attempted = False
    retry_client = None
    try:
        with native_host(exe, inputs=True) as host:
            retry_client = BusyRetryReads(host.client)
            host.client = retry_client
            record["workspace"] = str(host.workspace)
            path = installed
            if key == "ildaeil":
                path = private_path(host, host.workspace / "Plugins/Ildaeil-Synth.vst3")
                shutil.copytree(installed, path)  # all adjacent Carla bridge/discovery executables
                record["copiedBundle"] = str(path)
                record["nestedPlugin"] = {"path": str(AGML_DLL), "version": "2.3.1", "sha256": sha256(AGML_DLL)}
            record["stage"] = "scan"
            description = scan(host, path, name)
            record["description"] = description
            record["version"] = description["version"]
            record["loadedPath"] = description["path"]
            record["stage"] = "isolated_load" if mode_name == "per_instance" else "native_comparison_load"
            attempted = True
            if key in ("nexus", "ildaeil"):
                track_id, instance_id = load_template(host, description,
                    NEXUS_TEMPLATE if key == "nexus" else PROJECT_COPY,
                    "1017" if key == "nexus" else "3681", record, mode_name)
            else:
                if instrument:
                    loaded = host.edit("plugin.load", {"pluginId": description["id"], "newTrack": True,
                                                       "isolationMode": mode_name})
                    track_id, instance_id = loaded["trackId"], loaded["instanceId"]
                    wait_running(host, instance_id, mode_name=mode_name)
                    add_midi(host, track_id)
                else:
                    track_id = host.edit("track.add", {"name": name, "kind": "audio"})["trackId"]
                    source = private_path(host, host.workspace / "source.wav")
                    source_file(source)
                    host.edit("audio.import", {"trackId": track_id, "path": str(source), "startBeat": 0})
                    host.edit("track.gain", {"trackId": track_id, "db": 0})
                    record["sourceAudio"] = audio_measurement(host)
                    instance_id = host.edit("plugin.load", {"pluginId": description["id"], "trackId": track_id,
                                                           "isolationMode": mode_name})["instanceId"]
                    wait_running(host, instance_id, mode_name=mode_name)
            record["instanceId"] = instance_id
            record["trackId"] = track_id
            record["isolationAfterLoad"] = isolation(host, instance_id)
            controlled = []
            if key == "serum":
                for parameter in parameter_values(host, instance_id):
                    if "randphase" in parameter_key(parameter["name"]) or parameter["name"] == "Noise Level":
                        controlled.append(change_parameter(host, instance_id, parameter["name"], 0))
                if not any("randphase" in parameter_key(p["name"]) for p in controlled):
                    raise AssertionError("Serum random phase controls were not found")
                controlled.append(change_parameter(host, instance_id, "A Phase", 0.31))
            if key == "proq":
                for parameter, value, required in [("Band 1 Used", 1, True), ("Band 1 Enabled", 1, False),
                                                   ("Band 1 Frequency", 0.35, True), ("Band 1 Gain", 0.65, True),
                                                   ("Output Level", 0.44, False)]:
                    changed = change_parameter(host, instance_id, parameter, value, required=required)
                    if changed:
                        controlled.append(changed)
            record["controlledParameters"] = controlled
            record["stage"] = "audio_before_save"
            record["warmupBefore"] = warm(host, instance_id)
            record["audioBefore"] = audio_measurement(host)
            if key == "kontakt" and kontakt_drop and not record["audioBefore"]["audibleSignal"]:
                record["defaultAudioBeforePatchAttempt"] = record["audioBefore"]
                record["registeredNkiDrop"] = registered_kontakt_drop(host, instance_id)
                if record["registeredNkiDrop"].get("delivered"):
                    record["warmupAfterPatchDrop"] = warm(host, instance_id)
                    record["audioBefore"] = audio_measurement(host)
            record["audioRmsBefore"] = record["audioBefore"]["rms"]
            record["stage"] = "save_reopen"
            before_parameters = parameter_values(host, instance_id)
            host.edit("project.save")
            before_state = saved_state(host, instance_id)
            record["savedState"] = before_state
            host.edit("project.open", {"path": before_state["projectPath"]})
            record["isolationAfterReopen"] = wait_running(host, instance_id, mode_name=mode_name)
            after_parameters = parameter_values(host, instance_id)
            record["parameterContinuity"] = parameter_continuity(before_parameters, after_parameters)
            record["warmupAfter"] = warm(host, instance_id)
            record["audioAfter"] = audio_measurement(host)
            record["audioRmsAfter"] = record["audioAfter"]["rms"]
            host.edit("project.save")
            after_state = saved_state(host, instance_id)
            record["reopenedState"] = after_state
            if key == "ildaeil":
                record["stage"] = "stopped_save_growth"
                record["stoppedSaves"] = stopped_saves(host, instance_id, after_state)
                record["roundtripAndStoppedSaves"] = growth_summary([before_state["componentStateBytes"],
                    *record["stoppedSaves"]["componentStateBytes"]])
            record["persistedMode"] = before_state["mode"] == after_state["mode"] == mode_name
            record["stateBlobIdentical"] = before_state["stateSha256"] == after_state["stateSha256"]
            record["componentStateIdentical"] = before_state["componentStateSha256"] == after_state["componentStateSha256"]
            record["opaqueStateRestorationVerified"] = record["componentStateIdentical"]
            record["componentStateGrowthFactor"] = after_state["componentStateBytes"] / max(before_state["componentStateBytes"], 1)
            vendor_parameters = [p for p in before_parameters if parameter_key(p["name"]) not in ("dry", "wet", "drygain", "wetgain")]
            record["vendorParameterCount"] = len(vendor_parameters)
            if record["audioRmsBefore"] > 0 and record["audioRmsAfter"] > 0:
                record["rmsChangeDb"] = 20 * math.log10(record["audioRmsAfter"] / record["audioRmsBefore"])
            record["persistedState"] = bool(before_state["componentStateBytes"] and after_state["componentStateBytes"] and
                (record["componentStateIdentical"] or (vendor_parameters and record["parameterContinuity"]["persisted"]
                                                        and abs(record.get("rmsChangeDb", math.inf)) < 0.5)))
            record["statePersistenceCriterion"] = "Same genuine component-state bytes, or stable vendor parameter IDs/values plus before/after RMS within 0.5 dB"
            record["controlledParametersPersisted"] = all(any(p["id"] == expected["id"] and
                abs(p["normalized"] - expected["normalized"]) < 0.0002 for p in after_parameters) for expected in controlled)
            record["isolationFinal"] = isolation(host, instance_id)
            if record["isolationFinal"].get("status") != "running" or record["isolationFinal"].get("crashCount", 0):
                record["persistedState"] = None
                record["opaqueStateRestorationVerified"] = False
                record["limitation"] = "A processor fault invalidates the state-continuity acceptance; serialized bytes may be a coherent fallback cache"
                raise AssertionError(f"Instance faulted during {mode_name} acceptance: " + json.dumps(record["isolationFinal"]))
            if key == "proq":
                source_rms = record["sourceAudio"]["rms"]
                ratio = record["audioRmsBefore"] / max(source_rms, 1e-20)
                record["processedToBypassRmsRatio"] = ratio
                if abs(20 * math.log10(max(ratio, 1e-20))) < 0.5:
                    raise AssertionError("Configured Pro-Q EQ/output controls did not measurably change source audio")
            if not (record["audioBefore"]["audibleSignal"] and record["audioAfter"]["audibleSignal"]):
                record["status"] = "not_verified" if key in ("kontakt", "omnisphere") else "unsupported"
                record["error"] = ("Default instrument produced no measurable signal; a known sound-producing hosted patch is unavailable through the tested JSON API"
                                   if key in ("kontakt", "omnisphere") else "Saved fixture produced silence before or after reopening")
                if record["status"] == "not_verified":
                    record["limitation"] = "Native NKI/MLT files are not fabricated into VST3 state; no editor automation was used"
                return
            if not record["persistedMode"] or not record["controlledParametersPersisted"]:
                raise AssertionError("Isolation mode or plugin state continuity was not established")
            if not record["persistedState"]:
                record["status"] = "not_verified"
                record["error"] = "Signal survived reopen, but serialized component state changed and parameter/audio equivalence could not establish state continuity"
                return
            growth = record.get("stoppedSaves", {})
            if record["componentStateGrowthFactor"] > 2 or growth.get("persistentGrowth") or growth.get("stoppedReason"):
                record["parameterAndAudioContinuity"] = record["parameterContinuity"]["persisted"] and abs(record.get("rmsChangeDb", math.inf)) < 0.5
                record["persistedState"] = None
                record["status"] = "not_verified"
                record["error"] = "Audio and mode survived reopen, but component state growth or an incomplete stopped-save check leaves usability unverified"
                record["limitation"] = "Parameter/audio equivalence does not establish exact opaque-state restoration or attribute the growth to the plugin versus host validation"
                if mode_name == "per_instance" and (growth.get("persistentMultiplicativeGrowth") or record.get("roundtripAndStoppedSaves", {}).get("persistentMultiplicativeGrowth")):
                    record["suggestedMode"] = "in_process"
                    record["suggestion"] = "Main-process exception suggested pending a fix; native comparison must establish whether that mode avoids the observed growth"
                return
            record["status"] = "supported"
            record["stage"] = "complete"
    except Exception as error:
        record["status"] = "unsupported" if attempted else "not_verified"
        record["error"] = f"{type(error).__name__}: {error}"
        record["traceback"] = traceback.format_exc()
    finally:
        record["finishedAt"] = utc_now()
        record["readOnlyBusyRetries"] = retry_client.retries if retry_client is not None else {}
        if record.get("status") == "unsupported" and mode_name == "per_instance":
            record["suggestedMode"] = "in_process"
            record["suggestion"] = "Try main-process mode for this installed version; that alternative was not verified by this run"


def growth_comparison(isolated, native):
    """Describe measured attribution evidence, without asserting a root cause."""
    result = {"isolatedStatus": isolated.get("status"), "nativeStatus": native.get("status"),
              "nativeComparisonHostStarted": bool(native.get("workspace")),
              "nativeModeActuallyTested": native.get("isolationAfterLoad", {}).get("mode") == "in_process",
              "pluginRootCauseProven": False}
    if "reopenedState" not in isolated or "reopenedState" not in native:
        result["attribution"] = "Incomplete comparison: one mode did not reach post-reopen state capture"
        return result
    remote_growth = isolated.get("componentStateGrowthFactor", 1) > 2 or isolated.get("stoppedSaves", {}).get("persistentGrowth", False)
    native_growth = native.get("componentStateGrowthFactor", 1) > 2 or native.get("stoppedSaves", {}).get("persistentGrowth", False)
    remote_complete = isolated.get("stoppedSaves", {}).get("allRequestedSavesCompleted", False)
    native_complete = native.get("stoppedSaves", {}).get("allRequestedSavesCompleted", False)
    result.update(isolatedGrowthObserved=remote_growth, nativeGrowthObserved=native_growth,
                  isolatedRoundtripFactor=isolated.get("componentStateGrowthFactor"), nativeRoundtripFactor=native.get("componentStateGrowthFactor"),
                  isolatedStoppedSavesComplete=remote_complete, nativeStoppedSavesComplete=native_complete,
                  isolatedStoppedBytesMayBeCached=isolated.get("stoppedSaves", {}).get("statesMayBeCached", False))
    if remote_growth and native_growth:
        result["attribution"] = "Growth also occurs in the native baseline; plugin serialization or shared host state handling remains a candidate. This does not isolate a plugin-only cause"
        isolated.pop("suggestedMode", None)
        isolated["suggestion"] = "No stable fallback mode established; both measured modes showed state growth"
    elif remote_growth:
        result["attribution"] = ("Growth observed only in the isolated path in this bounded comparison; investigate remote validation/capture/restore behavior"
                                  if native_complete else "Isolated growth observed, but the native stopped-save baseline is incomplete; no stable fallback established")
        if native_complete and native.get("status") == "supported":
            isolated["suggestedMode"] = "in_process"
            isolated["suggestion"] = "Use the measured native exception pending the isolated state-growth fix; native load/audio/reopen and stopped saves passed this bounded comparison"
    elif native_growth:
        result["attribution"] = ("Growth observed only in the native baseline in this bounded comparison" if remote_complete
                                  else "Native growth observed, but the isolated stopped-save baseline is incomplete")
    else:
        result["attribution"] = ("No greater-than-2x roundtrip or persistent stopped-save growth observed in either measured mode"
                                  if remote_complete and native_complete else "No growth established, but one or both stopped-save sequences are incomplete")
    return result


def self_test():
    text = '<EDIT><TRACK id="1"><PLUGIN id="2" state="9.vendor-state" base64:layout="abc"/></TRACK></EDIT>'
    parsed = parse_edit_xml(text)
    encoded = ET.tostring(parsed, encoding="unicode")
    assert "base64:layout" in encoded and read_back(encoded).get("state") == "9.vendor-state"
    before = [{"id": "gain", "name": "Gain", "normalized": 0.5}]
    assert parameter_continuity(before, copy.deepcopy(before))["persisted"]
    assert not parameter_continuity(before, [{"id": "gain", "name": "Gain", "normalized": 0.7}])["persisted"]
    assert parameter_key("Band 1 Frequency") == "band1frequency"
    assert len(midi_notes()) == 4
    assert juce_block("1.A.") == b"\x01"
    payload = dropfiles_payload("C:/fixture.nki", 20, 30)
    assert struct.unpack("<IiiII", payload[:20]) == (20, 20, 30, 0, 1)
    assert payload[20:].decode("utf-16le") == "C:/fixture.nki\0\0"
    assert not growth_summary([10, 10, 10, 10])["persistentGrowth"]
    assert growth_summary([10, 80, 640])["persistentMultiplicativeGrowth"]
    assert not growth_summary([10, 80])["persistentMultiplicativeGrowth"]
    assert growth_summary([10, 11, 12, 13])["persistentGrowth"]
    class SaveHost:
        def __init__(self):
            self.saves = 0
        def read(self):
            return {"playing": False, "recording": False}
        def edit(self, method):
            assert method == "project.save"
            self.saves += 1
    stable_host = SaveHost()
    sequence = stopped_saves(stable_host, "test", {"componentStateBytes": 100},
                             state_reader=lambda *_: {"componentStateBytes": 100})
    assert stable_host.saves == 3 and sequence["allRequestedSavesCompleted"]
    guarded_host = SaveHost()
    sequence = stopped_saves(guarded_host, "test", {"componentStateBytes": 1_000_000},
                             state_reader=lambda host, _: {"componentStateBytes": 1_000_000 * 8 ** host.saves})
    assert guarded_host.saves == 2 and sequence["stoppedReason"] and not sequence["allRequestedSavesCompleted"]
    class BusyOnce:
        def __init__(self):
            self.calls = 0
        def call(self, method):
            self.calls += 1
            if self.calls == 1:
                raise RuntimeError("Session is busy with another request; retry after it completes")
            return {"ok": True}
    retry = BusyRetryReads(BusyOnce())
    assert retry.call("jobs.get")["ok"] and retry.retries == {"jobs.get": 1}
    edit_client = BusyOnce()
    try:
        BusyRetryReads(edit_client).call("project.save")
        raise AssertionError("Mutating requests must not be retried")
    except RuntimeError:
        assert edit_client.calls == 1
    for path, name, source_id in [(NEXUS_TEMPLATE, "Nexus", "1017"), (PROJECT_COPY, "Ildaeil-Synth", "3681")]:
        if path.exists():
            plugin, notes = source_template(path, name, source_id)
            assert notes and component_state(plugin.get("state"))["componentStateBytes"] > 100
    print("Real-plugin harness helper checks passed; no hosts, copies, or audio devices were started.")


def read_back(text):
    return parse_edit_xml(text).find(".//PLUGIN")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", choices=["all", *CASES], default="all")
    parser.add_argument("--resume", action="store_true", help="Preserve other cases from the same executable hash")
    parser.add_argument("--compare-ildaeil-native", action="store_true",
                        help="After isolated cases, test the same genuine Ildaeil fixture in a separate private native host")
    parser.add_argument("--compare-omnisphere-native", action="store_true",
                        help="After isolated cases, compare Omnisphere loading and state capture in a separate private native host")
    parser.add_argument("--kontakt-registered-drop", action="store_true",
                        help="Only if Kontakt defaults silent, briefly open its editor and try one NKI drop to an existing registered native target; no clicks")
    parser.add_argument("--self-test", action="store_true", help="Check pure helpers without launching any native host")
    options = parser.parse_args()
    if options.compare_ildaeil_native and options.only not in ("all", "ildaeil"):
        parser.error("--compare-ildaeil-native requires --only all or --only ildaeil")
    if options.compare_omnisphere_native and options.only not in ("all", "omnisphere"):
        parser.error("--compare-omnisphere-native requires --only all or --only omnisphere")
    if options.self_test:
        self_test()
        return 0
    digest = sha256(options.exe)
    report = {"applicationSha256": digest, "startedAt": utc_now(), "results": {},
              "method": "Sequential private native_host(inputs=True); actual 48kHz float WAV audio before/after project save/reopen; three-second hosted-device real-time warmups",
              "physicalHardware": False, "desktopAutomation": False, "humanListening": False,
              "mouseKeyboardInput": False, "computerUseClicks": False,
              "registeredKontaktDropOptIn": options.kontakt_registered_drop,
              "statusMeaning": {"supported": "This installed version produced signal and retained mode/state in this test",
                                "unsupported": "The attempted isolated acceptance failed; this is not a claim about other versions",
                                "not_verified": "Missing fixture, no demonstrated sound-producing default patch, or pre-load infrastructure failure"}}
    if options.resume and REPORT.exists():
        previous = json.loads(REPORT.read_text(encoding="utf-8"))
        if previous.get("applicationSha256") != digest:
            raise AssertionError("Cannot combine acceptance results from different executables")
        report["results"] = previous.get("results", {})
        report["comparisons"] = previous.get("comparisons", {})
    selected = list(CASES) if options.only == "all" else [options.only]
    report["requestedOrder"] = selected
    for key in selected:
        record = {}
        report["results"][key] = record
        report["running"] = key
        publish(report)
        print("Testing", key, flush=True)
        run_case(options.exe, key, record, kontakt_drop=options.kontakt_registered_drop)
        if record.get("registeredNkiDrop") is not None:
            report["desktopAutomation"] = True
            report["desktopAutomationMethod"] = "Brief own-child editor open/close and optional single registered Win32 file-drop API; no mouse/keyboard/CUA"
        publish(report)
        print(key, record["status"], record.get("error", ""), flush=True)
    if options.compare_ildaeil_native:
        comparison = report.setdefault("comparisons", {})
        native = {}
        comparison["ildaeilNative"] = native
        report["running"] = "ildaeil_native_comparison"
        publish(report)
        print("Testing Ildaeil native comparison", flush=True)
        run_case(options.exe, "ildaeil", native, mode_name="in_process")
        comparison["ildaeilGrowthAttribution"] = growth_comparison(report["results"]["ildaeil"], native)
        publish(report)
        print("Ildaeil native comparison", native["status"], native.get("error", ""), flush=True)
    if options.compare_omnisphere_native:
        comparison = report.setdefault("comparisons", {})
        native = {}
        comparison["omnisphereNative"] = native
        report["running"] = "omnisphere_native_comparison"
        publish(report)
        print("Testing Omnisphere native comparison", flush=True)
        run_case(options.exe, "omnisphere", native, mode_name="in_process")
        isolated = report["results"]["omnisphere"]
        comparison["omnisphereLoadAttribution"] = {
            "isolatedStatus": isolated.get("status"),
            "nativeStatus": native.get("status"),
            "nativeModeActuallyTested": native.get("isolationAfterLoad", {}).get("mode") == "in_process",
            "isolatedStage": isolated.get("stage"),
            "nativeStage": native.get("stage"),
            "isolatedError": isolated.get("error"),
            "nativeError": native.get("error"),
            "authorizationCauseProven": False,
            "layoutCauseProven": False,
            "scope": "Same installed binary in fresh private hosts; native load success establishes a usable native startup path. Authorization or layout attribution requires a specific native error or child diagnostic.",
        }
        publish(report)
        print("Omnisphere native comparison", native["status"], native.get("error", ""), flush=True)
    report["running"] = None
    report["finishedAt"] = utc_now()
    report["allSixSupported"] = set(CASES).issubset(report["results"]) and all(
        report["results"][key].get("status") == "supported" for key in CASES)
    report["summary"] = {status: sum(row.get("status") == status for row in report["results"].values())
                         for status in ("supported", "unsupported", "not_verified")}
    publish(report)
    print(REPORT)
    return 0 if all(report["results"][key].get("status") == "supported" for key in selected) else 1


if __name__ == "__main__":
    raise SystemExit(main())
