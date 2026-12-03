// Browser-preview data for the TOMI structure view: what tomi.export returns for a small
// TOMI-built song (eight sections, Verse1 and Build repeated).
const loop = (bars: number) => [2, ...Array(bars * 16 - 1).fill(1)];
const four = [2, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0];

export function mockTomiExport() {
  const structure = ["Intro", "Verse1", "Build", "Drop1", "Verse1", "Build", "Drop2", "Outro"];
  const sections: [string, string, number][] = [["Intro", "Intro", 8], ["Verse1", "Verse", 16], ["Build", "PreChorus", 8],
    ["Drop1", "Chorus", 16], ["Drop2", "Chorus", 16], ["Outro", "Outro", 8]];
  const bars = Object.fromEntries(sections.map(([name, , n]) => [name, n]));
  let beat = 0;
  const occurrences = structure.map((section) => {
    const row = { section, markerId: null, startBeat: beat, endBeat: beat + bars[section] * 4, bars: bars[section] };
    beat = row.endBeat;
    return row;
  });
  const links = [
    "Intro->transform_whole->clip_pad->track_pad_strings", "Intro->transform_loop8->clip_atmos->track_atmos",
    "Intro->transform_riser_end->clip_reverse_cymbal->track_fx",
    "Verse1->transform_loop8->clip_piano->track_piano", "Verse1->transform_loop8->clip_bass->track_bass",
    "Verse1->transform_half_kick->clip_kick->track_kick", "Verse1->transform_offbeat_hat->clip_hat->track_hats",
    "Verse1->transform_loop4->clip_perc_loop->track_perc", "Verse1->transform_riser_end->clip_reverse_cymbal->track_fx",
    "Build->transform_loop8->clip_pad->track_pad_strings", "Build->transform_loop4->clip_arp->track_arp",
    "Build->transform_snare_roll->clip_snare_roll->track_clap", "Build->transform_four->clip_kick->track_kick",
    "Build->transform_riser_end->clip_riser->track_fx",
    "Drop1->transform_impact_start->clip_impact->track_fx", "Drop1->transform_chop->clip_stabs->track_piano",
    "Drop1->transform_loop4->clip_bass_drop->track_bass", "Drop1->transform_loop8->clip_lead->track_lead",
    "Drop1->transform_four->clip_kick->track_kick", "Drop1->transform_backbeat->clip_clap->track_clap",
    "Drop1->transform_sixteenth_hat->clip_hat->track_hats", "Drop1->transform_loop4->clip_vocal->track_vocal",
    "Drop2->transform_impact_start->clip_impact->track_fx", "Drop2->transform_chop->clip_stabs->track_piano",
    "Drop2->transform_loop4->clip_bass_drop->track_bass", "Drop2->transform_loop8->clip_lead->track_lead",
    "Drop2->transform_loop4->clip_arp->track_arp", "Drop2->transform_four->clip_kick->track_kick",
    "Drop2->transform_backbeat->clip_clap->track_clap", "Drop2->transform_sixteenth_hat->clip_hat->track_hats",
    "Drop2->transform_loop4->clip_vocal->track_vocal", "Drop2->transform_loop4->clip_perc_loop->track_perc",
    "Outro->transform_whole->clip_pad->track_pad_strings", "Outro->transform_whole->clip_piano->track_piano",
    "Outro->transform_loop8->clip_atmos->track_atmos",
  ];
  return {
    tomi: {
      Structure: structure,
      Sections: sections,
      Tracks: [["track_piano", "Midi"], ["track_pad_strings", "Midi"], ["track_bass", "Midi"], ["track_lead", "Midi"],
        ["track_arp", "Midi"], ["track_kick", "Audio"], ["track_clap", "Audio"], ["track_hats", "Audio"], ["track_perc", "Audio"],
        ["track_vocal", "Audio"], ["track_fx", "Audio"], ["track_atmos", "Audio"]],
      Clips: [
        ["clip_piano", "Midi", "Chord", 8, "Plain", null, [1, 6, 3, 7]], ["clip_stabs", "Midi", "Chord", 4, "Fast", null, [1, 6, 3, 7]],
        ["clip_pad", "Midi", "Chord", 8, "Plain", null, [1, 6, 3, 7]], ["clip_bass", "Midi", "Bass", 8, "Plain", "clip_piano", null],
        ["clip_bass_drop", "Midi", "Bass", 4, "Fast", "clip_stabs", null], ["clip_lead", "Midi", "Melody", 8, "Normal", null, null],
        ["clip_arp", "Midi", "Arp", 4, "Fast", null, [1, 6, 3, 7]],
        ["clip_kick", "Audio", "Kick", ["Kshmr", "Punchy", "Kick"], false, false], ["clip_clap", "Audio", "Clap", ["Trap", "Clap"], false, false],
        ["clip_snare_roll", "Audio", "BuildUp", ["Orchestral", "Snare", "Roll"], false, false],
        ["clip_hat", "Audio", "ClosedHihat", ["Acoustic", "Closed", "Hat"], false, false],
        ["clip_perc_loop", "Audio", "Percussion", ["Acoustic", "Tom", "Loop"], true, false],
        ["clip_vocal", "Audio", "Vocal", ["Kshmr", "Vocal", "Arp"], true, false],
        ["clip_riser", "Audio", "Riser", ["White", "Noise"], false, false],
        ["clip_reverse_cymbal", "Audio", "ReverseCymbal", ["Zoom", "Reverse", "Cymbal"], false, true],
        ["clip_impact", "Audio", "Impact", ["Impact"], false, false], ["clip_atmos", "Audio", "Ambiance", ["Melody2", "Breakdown"], true, false],
      ],
      Transformations: [
        ["transform_whole", "general_transform", null], ["transform_loop4", "general_transform", loop(4)],
        ["transform_loop8", "general_transform", loop(8)], ["transform_chop", "general_transform", [2, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0]],
        ["transform_four", "drum_transform", four], ["transform_half_kick", "drum_transform", [2, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0]],
        ["transform_backbeat", "drum_transform", [0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0]],
        ["transform_offbeat_hat", "drum_transform", [0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 2, 0]],
        ["transform_sixteenth_hat", "drum_transform", [2, 0, 2, 2, 2, 0, 2, 2, 2, 0, 2, 2, 2, 0, 2, 2]],
        ["transform_snare_roll", "drum_transform", [...Array(4).fill(four).flat(), ...Array(32).fill(0).map((_, i) => (i % 2 ? 0 : 2)), ...Array(32).fill(2)]],
        ["transform_riser_end", "fx_transform", false], ["transform_impact_start", "fx_transform", true],
      ],
      Links: links,
    },
    warnings: [],
    sameContent: [],
    occurrences,
    trackIds: {},
    context: { bpm: 128, key: "F minor", beatsPerBar: 4, stepsPerBar: 16 },
  };
}
