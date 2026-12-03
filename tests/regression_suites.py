"""Frozen P1 commands with explicit quick selections and timing dependencies."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
SUITES = [
    ('ara', [sys.executable, 'tests/test_ara.py', '--report',
             '.runtime/p1-ara-acceptance.json'], 'p1-ara-acceptance.json'),
    ('pitch_engines', [sys.executable, 'tests/test_pitch_engines.py', '--report',
                       '.runtime/p1-pitch-engine-acceptance.json'], 'p1-pitch-engine-acceptance.json'),
    ('pitch_edit', [sys.executable, 'tests/test_pitch_edit.py', '--report',
                    '.runtime/p1-pitch-edit-acceptance.json'], 'p1-pitch-edit-acceptance.json'),
    ('analysis', [sys.executable, 'tests/test_analysis.py', '--stage', 'all', '--require-reference',
                  '--report', '.runtime/p1-analysis-acceptance.json'], 'p1-analysis-acceptance.json'),
    ('polyphony_short', [sys.executable, 'tests/test_polyphony_short.py', '--report',
                        '.runtime/p1-polyphony-short-acceptance.json'], 'p1-polyphony-short-acceptance.json'),
    ('polyphony_short_metrics', [sys.executable, '-m', 'unittest', 'discover', '-s', 'tests',
                                '-p', 'test_polyphony_short_metrics.py'], None),
    ('basic_pitch_decoder', [str(ROOT/'build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe')], None),
    ('isolation', [sys.executable, 'tests/run_isolation_regressions.py'], 'isolation-phase1-product-regressions.json'),
    ('sync', [sys.executable, 'tests/test_sync_native.py'], None),
    ('commands', [sys.executable, 'tests/test_commands_v2.py'], 'commands-v2.json'),
    ('webhost', [sys.executable, 'tests/test_webhost.py'], None),
    ('fader', [sys.executable, 'tests/test_fader_live.py'], 'fader-live.json'),
    ('realtime_observation', [sys.executable, 'tests/test_realtime_observation.py'], None),
    ('realtime_latency', [sys.executable, 'tests/test_realtime_latency.py'], None),
    ('fader_ui', ['node', 'ui/tests/fader-live.mjs'], None),
    ('automation', [sys.executable, 'tests/test_automation_modes.py'], 'automation-modes.json'),
    ('write_same_value', [sys.executable, 'tests/test_write_same_value.py'], None),
    ('folders', [sys.executable, 'tests/test_folders.py'], 'folders.json'),
    ('vca', [sys.executable, 'tests/test_vca.py'], 'vca.json'),
    ('midi_learn', [sys.executable, 'tests/test_midi_learn.py'], 'midi-learn.json'),
    ('mcu', [sys.executable, 'tests/test_mcu.py'], None),
    ('midi_tools', [sys.executable, 'tests/test_midi_tools.py'], 'midi-tools.json'),
    ('builtin_dynamics', [sys.executable, 'tests/test_builtin_dynamics.py', '--report', '.runtime/p1-dynamics-acceptance.json'], 'p1-dynamics-acceptance.json'),
    ('builtin_eq_meters', [sys.executable, 'tests/test_builtin_eq_meters.py', '--report', '.runtime/p1-eq-meters-acceptance.json'], 'p1-eq-meters-acceptance.json'),
    ('sampler_drums', [sys.executable, 'tests/test_sampler_drums.py', '--report', '.runtime/p1-sampler-drums-acceptance.json'], 'p1-sampler-drums-acceptance.json'),
    ('presets', [sys.executable, 'tests/test_presets.py'], None),
    ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic'], 'isolation-phase1-verification.json'),
    ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture'], 'vst2-verification.json'),
    ('pdc', [sys.executable, 'tests/test_pdc.py'], 'pdc-verification.json'),
]
SUITES.extend([
    ('sync_store', ['node', 'tests/test_sync_store.mjs'], None),
    ('sync_ui', [sys.executable, 'tests/test_sync_ui.py', '--synthetic'], None),
    ('mcp', [sys.executable, '-m', 'unittest', 'discover', '-s', 'ai', '-p', 'test_*.py'], None),
])
P1_UI_STEMS = (
    'ara', 'automation-modes', 'builtin-dynamics', 'builtin-eq-meters',
    'device-kit', 'folders', 'isolation', 'midi-controllers', 'midi-mapping',
    'midi-tools', 'pitch-edit', 'sampler-drums', 'vca',
)
SUITES.extend(('ui_' + stem, ['node', str(Path('ui/tests') / f'{stem}.mjs')], None)
              for stem in P1_UI_STEMS)

# Every listed name is an existing CLI case. None of these alter assertion thresholds.
CASE_NAMES = {
    'ara': 'sdk ordinary reference_audio reference_regions_history reference_persistence reference_render_edit_stress production_ui real_plugins',
    'pitch_edit': 'detection_edits quantization modulation_formants routing_consonants time rubberband_curves host cache_recovery realtime production_ui',
    'pitch_tune': 'state timing consistency synthetic controls cpu',
    'analysis': 'contracts melody rhythm key foundation application stretch polyphony poly_application sensitivity ui',
    'fader': 'undo realtime automation targets benchmark',
    'automation': 'contract off read touch latch write loop audio vst3 vst2 in_process_vst3 in_process_vst2 quality targets restrictions short delayed_vst3 delayed_vst2 stop_vst3 stop_vst2 fixture_trigger',
    'vca': 'nested membership modes edges positive sends positive_live render_edges realtime',
    'midi_learn': 'guard learn resolution pickup focus_persistence automation plugins recording callback_direct latency_contract realtime',
    'mcu': 'templates knob_template controls_feedback touch_automation two_units persistence_validation meters recording_restrictions pending_shutdown',
    'midi_tools': 'quantize scales merge tools arp mcp',
    'builtin_dynamics': 'limiter limiter_music gate saturation wet_alignment multiband cpu wrapper_cpu latency_switches host automation midi mcp',
    'builtin_eq_meters': 'eq loudness lra true_peak spectrum host automation midi realtime wrapper_cpu mcp grouped_gestures webview dynamics_regression',
    'sampler_drums': 'root_pitch loop_envelopes voices_filters live_waveform_controls host_assets uploads slice_zones drum_patterns_kits outputs_sends presets legacy realtime wrapper_cpu mcp webview production_ui spectrum_fader automation midi previous_stages',
    'basic': 'basic',
    'vst2': 'ott serum preference fixture',
    'pdc': 'insert_0 insert_1 insert_37 insert_64 insert_256 insert_1000 insert_4096 serial bypass master groups send_pre send_post sidechain parallel multiout midi automation dynamic recording_zero recording_driver recording_plugin renders instrument_freeze isolated_insert isolated_groups isolated_send_pre isolated_send_post isolated_renders isolated_dynamic',
    'stems': 'folders_undo_reopen fades_alignment modes_mono_high cancel_stale pipeline_reference tamper_mcp fractional_alignment progress_replacement performance ui',
    'smart_tempo': 'detection contracts ranges legacy_midi recording editing conform performance mcp ui_node ui',
    'mix_assistant': 'polarity diagnostics_and_solver reference_and_audition apply_undo_stale cancel_and_isolation realtime_performance mcp ui_node',
}
CASE_NAMES = {name: tuple(value.split()) for name, value in CASE_NAMES.items()}
CASE_NAMES['pdc'] += ('isolated_sidechain', 'isolated_multiout', 'isolated_midi_out',
                      'isolated_midi_offsets', 'isolated_sidechain_repeat', 'isolated_routing_faults', 'dynamic_sweep')
if Path(r'C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3').exists():
    CASE_NAMES['pdc'] += ('isolated_pro_q_sidechain',)
CASE_NAMES['pdc'] += ('isolated_automation', 'builtin_sampler_zero', 'builtin_drum_machine_zero', 'builtin_limiter_short', 'builtin_limiter_long', 'builtin_limiter_true_peak', 'builtin_gate_zero', 'builtin_gate_lookahead', 'builtin_saturator_off', 'builtin_saturator_2x', 'builtin_saturator_4x', 'builtin_limiter_bypass', 'builtin_saturator_bypass', 'builtin_eq_zero', 'builtin_lufs_zero', 'builtin_spectrum_zero')

MATRIX_CASES = {
    'pitch_engines': tuple(f'{vowel}-{frequency}-48000' for vowel in ('a', 'e', 'u')
                           for frequency in (90.0, 110.0, 147.0)) +
                     ('a-110-44100', 'a-110-96000', 'a-110-vibrato-drift',
                      'a-115-equivalent-48000', 'u-115-equivalent-48000', 'a-115-equivalent-96000'),
    'polyphony_short': tuple(str(index) for index in range(32)),
}

QUICK = {
    'ara': ('sdk', 'ordinary', 'reference_audio', 'real_plugins'),
    'pitch_engines': ('a-115-equivalent-48000',),
    'pitch_edit': ('detection_edits', 'host'),
    'pitch_tune': ('state', 'timing', 'synthetic'),
    'analysis': ('contracts', 'melody', 'poly_application'),
    'polyphony_short': ('0', '8', '16', '24'),
    'isolation': ('integration.py',),
    'fader': ('undo', 'realtime'),
    'automation': ('contract', 'touch', 'audio'),
    'vca': ('nested', 'membership', 'realtime'),
    'midi_learn': ('guard', 'learn', 'callback_direct', 'latency_contract'),
    'mcu': ('templates', 'controls_feedback'),
    'midi_tools': ('quantize', 'arp', 'mcp'),
    'builtin_dynamics': ('limiter', 'host', 'latency_switches'),
    'builtin_eq_meters': ('eq', 'host', 'realtime'),
    'sampler_drums': ('root_pitch', 'host_assets', 'drum_patterns_kits', 'realtime'),
    'vst2': ('preference', 'fixture'),
    'pdc': ('insert_37', 'serial', 'renders', 'isolated_insert', 'isolated_sidechain_repeat'),
    'stems': ('folders_undo_reopen', 'fades_alignment', 'cancel_stale', 'tamper_mcp'),
    'smart_tempo': ('contracts', 'editing', 'conform', 'performance', 'mcp', 'ui_node'),
    'mix_assistant': ('polarity', 'diagnostics_and_solver', 'apply_undo_stale', 'realtime_performance', 'mcp', 'ui_node'),
}

# Whole-suite serialization uses '*'. Nested stage replays include timed CPU and
# callback gates and therefore hold the same lease as their parents.
REALTIME = {
    'pitch_engines': ('*',),
    'pitch_edit': ('realtime',),
    'pitch_tune': ('timing', 'consistency', 'cpu'),
    'analysis': ('foundation',),
    'webhost': ('*',),
    'pdc': ('*',),
    'fader': ('realtime', 'automation', 'benchmark'),
    'automation': ('*',),
    'vca': ('positive_live', 'realtime'),
    'midi_learn': ('latency_contract', 'realtime'),
    'mcu': ('pending_shutdown',),
    'builtin_dynamics': ('cpu', 'wrapper_cpu', 'latency_switches'),
    'builtin_eq_meters': ('realtime', 'wrapper_cpu', 'dynamics_regression'),
    'sampler_drums': ('realtime', 'wrapper_cpu', 'spectrum_fader', 'previous_stages'),
    'sync_ui': ('*',),
    'stems': ('performance',),
    'ai_players': ('*',),
    'smart_tempo': ('detection', 'performance'),
    'mix_assistant': ('*',),
}

# Full defaults are exactly the starting HEAD's P1 list. P2 can also be selected
# explicitly in full, and is always included in quick.
EXTRA_SUITES = [
    ('pitch_tune', [sys.executable, 'tests/test_pitch_tune.py'], 'pitch-tune-acceptance.json'),
    ('stems', [sys.executable, 'tests/test_stems.py', '--separation', '--stage', 'integration'],
     'stems-integration.json'),
    ('ai_players', [sys.executable, 'tests/test_ai_players.py', '--stage', 'C'],
     'ai-players.json'),
    ('smart_tempo', [sys.executable, 'tests/test_smart_tempo.py'],
     'smart-tempo.json'),
    ('mix_assistant', [sys.executable, 'tests/test_mix_assistant.py'],
     'mix-assistant.json'),
    ('tomi', [sys.executable, 'tests/test_tomi.py'], None),
]
SPECIALIZED_SUITES = [
    ('score_pages', [sys.executable, 'tests/test_score_pages.py', '--xsd',
                     str(ROOT / '.runtime/score-pages/xsd')], None),
    ('score_unicode', [sys.executable, 'tests/test_score_unicode.py', '--xsd',
                       str(ROOT / '.runtime/score-pages/xsd')], None),
]
EXTRA_SUITES.extend(('ui_' + p.stem, ['node', str(p.relative_to(ROOT))], None)
                    for p in sorted((ROOT/'ui/tests').glob('*.mjs'))
                    if p.stem != 'fader-live' and p.stem not in P1_UI_STEMS)
REPORTS = {'sync': 'sync-native-verification.json', 'webhost': 'webhost-verification.json',
           'mcu': 'midi-learn.json', 'presets': 'presets-verification.json',
           'sync_ui': 'sync-large-ui-verification.json', 'ai_players': 'ai-players.json',
           'smart_tempo': 'smart-tempo.json', 'mix_assistant': 'mix-assistant.json'}
CONTAINERS = {'builtin_dynamics': ('acceptance',), 'builtin_eq_meters': ('stageB', 'acceptance'), 'pitch_tune': ('cases',),
              'sampler_drums': ('stageC', 'acceptance'), 'midi_tools': ('acceptance',),
              'midi_learn': ('stageA', 'cases'), 'mcu': ('stageB', 'cases'), 'basic': ('groups',),
              'ai_players': ('stageC', 'cases')}


def case_rows(name, data):
    rows = data
    for part in CONTAINERS.get(name, ('cases',)):
        rows = rows.get(part, {})
    return rows if isinstance(rows, dict) else {}


def selected_cases(name, tier):
    full = CASE_NAMES.get(name, MATRIX_CASES.get(name, ()))
    return QUICK.get(name, full) if tier == 'quick' else full


def is_realtime(name, cases=()):
    sensitive = REALTIME.get(name, ())
    return '*' in sensitive or bool(set(cases).intersection(sensitive))
