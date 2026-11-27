# Sample library

Set source roots with **library.folders_set**, then start **library.scan**. Search can page results by filename, category, package, tempo, key, kind and favorites. The pack filter matches the complete pack name without regard to case. Category and metadata come from the relative path, filename and media headers. Audio duration comes from the reader. MIDI duration comes from the standard MIDI file tempo map.

The host opens media for reading. Drag audio to an arrangement track with **audio.import** or MIDI with **midi.import**. Use **drum.pad_set** for an empty drum-machine pad and **drum.pad_replace** to replace a populated pad while retaining its controls. Audio imports and drum pad operations copy sources to the current project's Assets. Favorites and tags belong to the library and are available across projects.

## 分类和文件夹浏览

分类先找文件名中的明确乐器词，再从直接父目录逐级向上查找。扫描根目录名不参与分类。识别下划线、驼峰和数字边界，以及常用中文乐器和音效名。第一层子目录的名称作为 pack，根目录里的散装文件使用根目录名。MIDI 保留 kind 为 `midi`，并在 `folderCategory` 记录从父目录推断的类别。现有索引可用已缓存的文件元数据重算，新索引持久化分类版本。

文件名、直接父目录含 `loop` 或 `loops`，或者文件名带 BPM 时，音频归为 Loop。其余按时长判断。鼓类在 **2.5 秒以下**、其他音频在 **4 秒以下**为单发，到达阈值即为 Loop。鼓 Loop 用 `loop_drum`，其他 Loop 用 `loop_melodic`，音效名称属于 `fx`。

- `library.tree {}` 返回 `{folders: [{path, name, count, categories}]}`，每行对应一个配置或已索引的扫描根目录。带 `{folder}` 时，返回该绝对路径下有索引条目的直接子目录。每行的 `count` 和 `categories` 汇总整个子树的已索引条目。
- `library.search {folder, recursive?}` 默认包括子目录。传 `recursive: false` 时只返回该路径的直接文件。

## 真实音源只读分类统计

开发版宿主索引成功 9,028 条，跳过 681 个无法读入的受支持扩展名文件，耗时 14.5 秒。成功索引的音频中，单发 4,332 条（49.8%），Loop 4,365 条（50.2%）。另有 MIDI 331 条。鼓类单发 2,649 条，共 13 个 pack，识别出 20 套鼓。

类别计数包含该类别下的 MIDI 条目。

| 类别 | 条数 |
| --- | ---: |
| `808` | 131 |
| `bass` | 262 |
| `brass` | 75 |
| `clap` | 397 |
| `crash` | 18 |
| `cymbal` | 4 |
| `drum` | 105 |
| `fill` | 233 |
| `fx` | 478 |
| `guitar` | 25 |
| `hihat_closed` | 127 |
| `hihat_open` | 88 |
| `keys` | 31 |
| `kick` | 580 |
| `loop_drum` | 1,575 |
| `loop_melodic` | 2,790 |
| `melodic` | 8 |
| `other` | 322 |
| `perc` | 372 |
| `ride` | 26 |
| `snare` | 410 |
| `strings` | 39 |
| `synth` | 287 |
| `tom` | 169 |
| `vocal` | 476 |

## Storage and background work

The host stores configured directories in its settings. The workspace stores **.runtime/library/index.json** and **.runtime/library/annotations.json**. A JSON index uses the host's existing serializer and requires no additional dependency. A scan stages a complete replacement in a temporary file and publishes it atomically. The current index remains searchable until the replacement succeeds. Annotations live separately so tags and favorites edited during a scan survive publication.

The scanner uses directory-entry modification time and size to avoid opening unchanged files. An unchanged pass skips rewriting a current-version index. A successful rescan prunes missing files from the scanned roots. Entries from roots outside the scan or temporarily unavailable roots remain in the cache. Set the search folder to narrow results to a particular root or subfolder. Only one library scan runs at a time. Cancel with **jobs.cancel** and poll **jobs.get** until it reports completion. A cancelled scan leaves the previous index intact.

The acceptance fixture scans 100,000 synthetic WAV paths twice and requires the warm scan to finish in under 10 seconds.

## Preview and kit assembly

The library shares the single preview output with take audition. A new preview replaces the previous one and can run alongside transport playback. Query **library.preview_status** for natural completion. A loop with a recognized BPM can be stretched with Signalsmith at its original pitch to the tempo at the playhead. Tempo-synced previews support mono or stereo loops up to 60 seconds with a time ratio of 0.25–4. The default preview gain is −12 dB. MIDI previews use a built-in tone and the file’s tempo map.

The drum machine uses MIDI notes 36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat, 45/47/50 toms, 49 crash, 51 ride and 54/56 percussion. The kit selects one pack by coverage, favoring a matching style. An explicit pack overrides that choice. Within a category it prioritizes that pack and avoids duplicates where it can. Missing categories are filled from other packs when available. An empty category has a null path and pack. A different seed selects a different variation where alternatives exist. Kit assembly replaces the existing instrument when it needs to install the drum machine. The complete change is one undo action.


### 从文件夹装载鼓套

`library.kits {pack?}` 返回数组，每项有 `id`、`name`、`pack`、`folder`、`pads` 和 `candidates`。同时含底鼓、军鼓和至少一种踩镲、拍手或通鼓的目录会被识别。识别会合并直接子目录，并允许 `Drums` 分类整体作为一套。只使用鼓机可装载的单发。候选按文件名自然顺序排列，`pads` 记录每个已分配鼓垫的首选路径，`candidates` 记录其余路径。通鼓文件名或目录名里的 Low/Floor、Mid、High 对应 GM 45、47、50，通用通鼓按文件名顺序填入这些位置。

`drum.kit_load_folder {trackId, kitId}` 使用相同的 GM 对照。必要时安装鼓机，一次撤销可恢复装载前的轨道。缺少的鼓垫返回空路径。装载后 `drum.pad_candidates` 默认返回当前套装该垫的候选，`drum.pad_replace` 仍负责替换和保留参数。

| `pads` / `candidates` 字段 | GM |
| --- | ---: |
| `kick` | 36 |
| `snare` | 38 |
| `clap` | 39 |
| `hihat_closed` | 42 |
| `hihat_open` | 46 |
| `tom_low` / `tom_mid` / `tom_high` | 45 / 47 / 50 |
| `crash` / `ride` | 49 / 51 |
| `perc` / `perc_aux` | 54 / 56 |
