# Sample library

Set source roots with **library.folders_set**, then start **library.scan**. Search can page results by filename, category, package, tempo, key, kind and favorites. The pack filter matches the complete pack name without regard to case. Category and metadata come from the relative path, filename and media headers. Audio duration comes from the reader. MIDI duration comes from the standard MIDI file tempo map.

The host opens media for reading. Drag audio to an arrangement track with **audio.import** or MIDI with **midi.import**. Use **drum.pad_set** for an empty drum-machine pad and **drum.pad_replace** to replace a populated pad while retaining its controls. Audio imports and drum pad operations copy sources to the current project's Assets. Favorites and tags belong to the library and are available across projects.

## Storage and background work

The host stores configured directories in its settings. The workspace stores **.runtime/library/index.json** and **.runtime/library/annotations.json**. A JSON index uses the host's existing serializer and requires no additional dependency. A scan stages a complete replacement in a temporary file and publishes it atomically. The current index remains searchable until the replacement succeeds. Annotations live separately so tags and favorites edited during a scan survive publication.

The scanner uses directory-entry modification time and size to avoid opening unchanged files. An unchanged pass skips rewriting the index. A successful rescan prunes missing files from the scanned roots. Entries from roots outside the scan or temporarily unavailable roots remain in the cache. Set the search folder to narrow results to a particular root or subfolder. Only one library scan runs at a time. Cancel with **jobs.cancel** and poll **jobs.get** until it reports completion. A cancelled scan leaves the previous index intact.

The acceptance fixture scans 100,000 synthetic WAV paths twice and requires the warm scan to finish in under 10 seconds. A read-only enumeration of the local loop volume found 10,568 files in 929 directories in about 0.50 seconds. The total included 8,913 WAV, 338 AIF, 19 MP3 and 439 MIDI files. The enumeration measured directory traversal and counted entries.

## Preview and kit assembly

The library shares the single preview output with take audition. A new preview replaces the previous one and can run alongside transport playback. Query **library.preview_status** for natural completion. A loop with a recognized BPM can be stretched with Signalsmith at its original pitch to the tempo at the playhead. Tempo-synced previews support mono or stereo loops up to 60 seconds with a time ratio of 0.25–4. The default preview gain is −12 dB. MIDI previews use a built-in tone and the file’s tempo map.

The drum machine uses MIDI notes 36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat, 45/47/50 toms, 49 crash, 51 ride and 54/56 percussion. The kit selects one pack by coverage, favoring a matching style. An explicit pack overrides that choice. Within a category it prioritizes that pack and avoids duplicates where it can. Missing categories are filled from other packs when available. An empty category has a null path and pack. A different seed selects a different variation where alternatives exist. Kit assembly replaces the existing instrument when it needs to install the drum machine. The complete change is one undo action.
