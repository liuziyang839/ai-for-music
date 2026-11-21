export type AccompRole = "bass" | "fifth" | "octave" | "chord" | "tone";
export type AccompMeter = readonly [number, 4 | 8];

export interface AccompHit {
  at: number;
  len: number;
  role: AccompRole;
  velocity: number;
  tone?: number;
  register?: "bass";
}

export interface AccompPattern {
  id: string;
  name: string;
  style: string;
  family: string;
  meter: AccompMeter;
  source: "POP909" | "规则";
  tip: string;
  swing?: number;
  hits: readonly AccompHit[];
}

type HitData = readonly [at: number, len: number, role: AccompRole, velocity: number, tone?: number, register?: "bass"];
type PatternData = readonly [id: string, name: string, tip: string, hits: readonly HitData[],
  meter?: AccompMeter, swing?: number];

const group = (family: string, style: string, data: readonly PatternData[], source: AccompPattern["source"] = "规则"): AccompPattern[] =>
  data.map(([id, name, tip, hits, meter = [4, 4], swing]) => ({
    id, name, family, style, meter, source, tip, swing,
    hits: hits.map(([at, len, role, velocity, tone, register]) => ({ at, len, role, velocity, tone, register })),
  }));

const bass = (at: number, len: number, velocity = .92): HitData => [at, len, "bass", velocity];
const fifth = (at: number, len: number, velocity = .8): HitData => [at, len, "fifth", velocity];
const octave = (at: number, len: number, velocity = .77): HitData => [at, len, "octave", velocity];
const chord = (at: number, len: number, velocity = .84): HitData => [at, len, "chord", velocity];
const tone = (at: number, len: number, index: number, velocity = .75): HitData => [at, len, "tone", velocity, index];

const bassTone = (at: number, len: number, index: number, velocity = .81): HitData =>
  [at, len, "tone", velocity, index, "bass"];

const chords = (positions: readonly number[], len: number, velocity = .82) =>
  positions.map((at, i) => chord(at, len, i === 0 ? Math.min(1, velocity + .1) : velocity));
const arpeggio = (order: readonly number[], step: number, len: number, velocity = .74) =>
  order.map((index, i) => tone(i * step, len, index, i % 4 === 0 ? velocity + .12 : velocity));

// Quarter-note beats within one bar. The library is imported only when accompaniment browsing needs it.
export const ACCOMP_PATTERNS: readonly AccompPattern[] = [
  ...group("流行与弹唱", "ballad", [
    // Observed in 33 distinct songs.
    ["ballad-half-bars", "抒情双段柱式", "半小节再触一次低音与和弦。", [
      [0.0, 1.5, "bass", 0.84],
      [0.0, 1.5, "chord", 0.99],
      [2.0, 1.25, "bass", 0.85],
      [2.0, 1.5, "chord", 0.96],
    ]],
    // Observed in 32 distinct songs.
    ["ballad-wide-arpeggio", "宽音域抒情琶音", "持续低音上叠加五度和八度，再展开上方声部。", [
      [0.0, 3.25, "bass", 0.75],
      [0.5, 2.625, "fifth", 0.58],
      [1.0, 1.25, "octave", 0.82],
      [1.5, 1.5, "tone", 0.74, 2],
      [2.0, 2.0, "tone", 1.0, 1],
      [2.5, 0.75, "octave", 0.68],
      [3.0, 1.0, "tone", 0.83, 0],
      [3.5, 0.5, "tone", 0.73, 2],
    ]],
    // Observed in 25 distinct songs.
    ["ballad-root-fifth", "抒情根五分解", "每半小节由根音与五度带出两个上方和弦音。", [
      [0.0, 1.75, "bass", 0.89],
      [0.5, 1.25, "fifth", 0.67],
      [1.0, 1.0, "tone", 0.91, 2],
      [1.5, 0.5, "tone", 0.8, 0],
      [2.0, 1.25, "bass", 0.87],
      [2.5, 0.75, "fifth", 0.69],
      [3.0, 1.0, "tone", 1.0, 2],
      [3.5, 0.5, "tone", 0.77, 0],
    ]],
  ], "POP909"),
  ...group("流行与弹唱", "pop_upbeat", [
    // Observed in 18 distinct songs.
    ["pop-upbeat-pulse", "快歌双和弦", "维持根音，在小节前后各打一记和弦。", [
      [0.0, 3.0, "bass", 0.99],
      [0.0, 1.25, "chord", 0.99],
      [2.0, 1.0, "chord", 0.95],
    ]],
    // Observed in 8 distinct songs.
    ["pop-upbeat-fifth", "五度拍点快歌", "两个主和弦之间用五度接续节拍。", [
      [0.0, 3.0, "bass", 0.98],
      [0.0, 1.25, "chord", 0.93],
      [1.0, 1.0, "fifth", 0.78],
      [2.0, 1.0, "chord", 0.94],
      [3.0, 0.875, "fifth", 0.78],
    ]],
    // Observed in 7 distinct songs.
    ["pop-upbeat-octave", "流行八度推进", "保持长根音，第二、四拍加轻八度。", [
      [0.0, 4.0, "bass", 1.0],
      [0.0, 1.25, "chord", 0.96],
      [1.0, 1.25, "octave", 0.53],
      [2.0, 1.0, "chord", 0.89],
      [3.0, 1.0, "octave", 0.63],
    ]],
  ], "POP909"),
  ...group("流行与弹唱", "piano_song", [
    // Observed in 4 distinct songs.
    ["piano-song-held", "弹唱长低音", "稳住低音，前后两次和弦给旋律留白。", [
      [0.0, 3.5, "bass", 0.88],
      [0.0, 1.625, "chord", 1.0],
      [2.0, 1.25, "chord", 0.95],
    ]],
    // Observed in 4 distinct songs.
    ["piano-song-counter", "弹唱交替反拍", "低音落在正拍，和弦跟在半拍之后。", [
      [0.0, 0.875, "bass", 0.96],
      [0.5, 0.375, "chord", 1.0],
      [1.0, 0.75, "fifth", 0.89],
      [1.5, 0.25, "chord", 0.99],
      [2.0, 1.25, "bass", 0.89],
      [2.5, 0.5, "chord", 0.98],
      [3.0, 0.75, "fifth", 0.88],
      [3.5, 0.25, "chord", 0.96],
    ]],
    // Observed in 4 distinct songs.
    ["piano-song-picked", "弹唱分解应答", "低音每半小节触发，和弦内音反复应答。", [
      [0.0, 1.75, "bass", 0.83],
      [0.5, 0.5, "tone", 0.72, 0],
      [1.0, 1.0, "tone", 0.98, 2],
      [1.5, 0.625, "tone", 0.62, 0],
      [2.0, 1.5, "bass", 0.82],
      [2.5, 0.625, "tone", 0.78, 0],
      [3.0, 1.0, "tone", 0.95, 2],
      [3.5, 0.5, "tone", 0.77, 0],
    ]],
  ], "POP909"),
  ...group("摇滚与根源", "rock", [
    ["rock-eighths", "八分强力和弦", "根音与五度交替强调强拍，配合重拍鼓组。", [
      ...[0, .5, 1, 1.5, 2, 2.5, 3, 3.5].flatMap(at => [bass(at, .38, at % 2 === 0 ? 1 : .81), fifth(at, .38)]),
    ]],
    ["rock-picked", "分解电吉他", "根音铺底，分解声部随第二拍推进。", [
      bass(0, 1.8), bass(2, 1.8), ...arpeggio([0, 2, 1, 2, 3, 2, 1, 2], .5, .42),
    ]],
    ["rock-push", "切分扫弦", "反拍提前推动和弦，末拍留出呼吸。", [
      bass(0, .75), fifth(2, .65), ...chords([0, .75, 1.5, 2, 2.75, 3.5], .38, .91),
    ]],
  ]),
  ...group("律动", "rnb", [
    ["rnb-late", "后拍暖和弦", "低音先行，上方和弦略晚进入。", [
      bass(0, .8), fifth(1.75, .6), bass(2.75, .7), ...chords([.25, 1.5, 2.25, 3.5], .42, .69),
    ]],
    ["rnb-broken", "新灵魂分层", "主和弦与高音回应交替。", [
      bass(0, 1.25), chord(.5, .65), tone(1.5, .3, 3), bass(2, .75), tone(2.75, .35, 2), chord(3.25, .55),
    ], [4, 4], .32],
    ["rnb-six-eight", "六八拍慢律动", "两组复拍，短和弦留出歌声空间。", [
      bass(0, .85), fifth(1.5, .7), ...chords([.5, 1, 2, 2.5], .32, .74),
    ], [6, 8]],
  ]),
  ...group("律动", "funk", [
    ["funk-sixteenth", "十六分切音", "短促和弦从十六分弱位顶进。", [
      bass(0, .24), fifth(1.5, .2), octave(2.75, .21), ...chords([.25, .75, 1.5, 2, 2.75, 3.25, 3.75], .15),
    ]],
    ["funk-one", "重拍起跳", "第一拍扎实，后面以交错断奏留白。", [
      bass(0, .35, 1), bass(2.5, .2), ...chords([0, .75, 1.25, 2.25, 3, 3.5], .16, .8),
    ]],
    ["funk-chanks", "弱位闷切", "上方和弦分散在拍后，配合短八度低音。", [
      bass(0, .23), octave(.75, .15), bass(1.75, .2), fifth(3.25, .15),
      ...chords([.5, 1, 1.75, 2.5, 3, 3.75], .13, .74),
    ]],
  ]),
  ...group("爵士", "jazz", [
    ["jazz-charleston", "查尔斯顿伴奏", "强拍与第二拍后半的两击，适合小编制三重奏。", [
      bass(0, 1.35), chord(0, .7, .92), chord(1.5, .85, .83), fifth(2.5, .8),
    ], [4, 4], .7],
    ["jazz-garland", "加兰式后半拍", "隔拍的弱起和弦与轻量低音呼应。", [
      bass(0, 1), chord(.5, .3, .85), fifth(2, 1), chord(2.5, .33, .79),
    ], [4, 4], .85],
    ["jazz-answer", "爵士问答", "和弦插入空拍，结尾的短击留给独奏接续。", [
      bass(0, .75), fifth(2, .6), ...chords([0, 1.5, 2.75, 3.5], .32, .72),
    ], [4, 4], .6],
  ]),
  ...group("爵士", "swing", [
    ["swing-walk", "四拍行走", "根、三度、五度与八度形成行走，轻轻带和弦。", [
      bass(0, .84), bassTone(1, .82, 1), fifth(2, .84), octave(3, .84), ...chords([1.5, 3.5], .24, .71),
    ], [4, 4], 1],
    ["swing-two", "两拍转四拍", "前半以根音铺底，后半用五度和八度推动。", [
      bass(0, 1.55), fifth(2, .86), octave(3, .84), ...chords([0, 1.5, 2.5], .32, .76),
    ], [4, 4], .8],
    ["swing-reverse", "下行行走", "八度先行，最后回到根音，和弦点在后拍。", [
      octave(0, .84), fifth(1, .83), bassTone(2, .82, 1), bass(3, .83), ...chords([.5, 2.5, 3.5], .22, .72),
    ], [4, 4], .9],
  ]),
  ...group("拉丁与加勒比", "bossa_nova", [
    ["bossa-syncopation", "经典波萨切分", "根音和五度交替，和弦从拍头走向切分。", [
      bass(0, 1.55), fifth(2, 1.6), ...chords([0, 1.5, 2.5, 3.5], .32, .72),
    ]],
    ["bossa-guitar", "尼龙弦波萨", "短上声部模仿右手指弹，低音保持连贯。", [
      bass(0, 1.3), fifth(1.5, .4), fifth(2, 1.3), bass(3.5, .38), ...chords([.5, 1.5, 2, 3], .38, .69),
    ]],
    ["bossa-double", "双击波萨", "每半小节一组双击，末拍上方独音作回应。", [
      bass(0, 1.5), fifth(2, 1.4), ...chords([0, .75, 2, 2.75], .3, .75), tone(3.5, .36, 2),
    ]],
  ]),
  ...group("拉丁与加勒比", "samba", [
    ["samba-short", "桑巴短切", "两拍一组快切分，低音交替支撑。", [
      bass(0, .53), fifth(1, .7), ...chords([.25, .75, 1.25, 1.75], .16, .86),
    ], [2, 4]],
    ["samba-answer", "桑巴应答", "低音偏重第二拍，高音和弦在前后应答。", [
      bass(0, .43, .77), octave(1, .75, .96), ...chords([0, .75, 1.5, 1.75], .16, .8),
    ], [2, 4]],
    ["samba-cross", "桑巴交错", "两组交错的十六分和弦拉出弹性。", [
      bass(0, .8), fifth(1.75, .22), bass(2, .85), octave(3, .74),
      ...chords([.25, .75, 1.5, 2, 2.75, 3.25, 3.75], .15, .84),
    ]],
  ]),
  ...group("拉丁与加勒比", "reggae_ska", [
    ["reggae-skank", "雷鬼反拍", "和弦在每拍后半短击，低音保持相对宽松。", [
      bass(0, 1.25), fifth(2, .7), bass(3.25, .6), ...chords([.5, 1.5, 2.5, 3.5], .18, .77),
    ]],
    ["reggae-one-drop", "单落点雷鬼", "第三拍低音落地，反拍和弦维持摇摆。", [
      chord(.5, .22), chord(1.5, .22), bass(2, 1.15, 1), chord(2.5, .22), chord(3.5, .22), octave(3.75, .2),
    ]],
    ["ska-quick", "斯卡快反拍", "根音和五度四拍交替，反拍更短更亮。", [
      bass(0, .36), fifth(1, .34), bass(2, .36), octave(3, .34), ...chords([.5, 1.5, 2.5, 3.5], .13, .94),
    ]],
  ]),
  ...group("拉丁与加勒比", "montuno", [
    ["montuno-octaves", "八度回应蒙图诺", "根音、上方和弦音与八度形成循环。", [
      bass(0, .38), ...arpeggio([0, 2, 1, 3, 0, 2, 1, 3], .5, .35, .82), octave(1.5, .36), octave(3.5, .36),
    ]],
    ["montuno-clave", "三二击点蒙图诺", "节奏先走三次短击，后半落在两次应答。", [
      bass(0, .55), fifth(1.5, .36), octave(2, .4), ...chords([0, .75, 1.5, 2.5, 3], .27, .84),
    ]],
    ["montuno-push", "低音提前蒙图诺", "低音在半拍提前，右手穿插单音与和弦。", [
      chord(0, .33), tone(.5, .33, 2), fifth(1.5, .4), chord(1.5, .33), tone(2, .34, 1),
      tone(2.5, .3, 2), chord(3, .38), bass(3.5, .35),
    ]],
  ]),
  ...group("摇滚与根源", "country", [
    ["country-boom", "乡村低音扫弦", "根、五分置第一和第三拍，扫弦放在后拍。", [
      bass(0, .76), chord(1, .36), fifth(2, .76), chord(3, .36),
    ]],
    ["country-travis", "交替低音指弹", "低音交替，上方声部模拟拇指与指尖交错。", [
      bass(0, .78), fifth(1, .72), bass(2, .76), fifth(3, .72), ...arpeggio([0, 2, 1, 2, 0, 3, 1, 2], .5, .34),
    ]],
    ["country-train", "火车节奏", "两个短扫弦跟在每次低音后面。", [
      bass(0, .78), fifth(2, .75), ...chords([.75, 1.25, 2.75, 3.25], .22, .78),
    ]],
  ]),
  ...group("摇滚与根源", "gospel", [
    ["gospel-triplet", "十二八拍福音", "四组复拍，每组末尾用短和弦推进。", [
      bass(0, 1.3), fifth(1.5, 1.05), octave(3, 1.15), bass(4.5, 1.1),
      ...chords([0, 1, 1.5, 2.5, 3.5, 4.5, 5.5], .41, .85),
    ], [12, 8]],
    ["gospel-stomp", "踏拍福音", "第一拍和弦压实，第二拍和末拍回应。", [
      bass(0, .84), octave(2, .92), ...chords([0, 1, 1.5, 2.5, 3, 3.5], .36, .89),
    ]],
    ["gospel-roll", "滚奏福音", "三连音式上行短句接整组和弦。", [
      bass(0, 1.35), tone(0, .29, 0), tone(1 / 3, .29, 1), tone(2 / 3, .29, 2),
      chord(1, .82), fifth(2.5, .65), chord(3.5, .4),
    ]],
  ]),
  ...group("古典与配乐", "classical", [
    ["classical-alberti", "阿尔贝蒂低音", "按低、高、中、高反复，适合古典主义织体。", [
      ...arpeggio([0, 2, 1, 2, 0, 2, 1, 2], .5, .43, .67),
    ]],
    ["classical-broken", "古典宽分解", "低音和上行分解在两个半小节交替。", [
      bass(0, 1.82), fifth(2, 1.82), ...arpeggio([0, 1, 2, 3, 0, 1, 2, 4], .5, .47, .73),
    ]],
    ["classical-six", "六八拍分解", "第三音稍亮，每组三个八分音符徐徐推进。", [
      bass(0, 1.3), fifth(1.5, 1.28), ...arpeggio([0, 1, 2, 0, 2, 3], .5, .47, .7),
    ], [6, 8]],
  ]),
  ...group("古典与配乐", "waltz", [
    ["waltz-bass-chord", "标准华尔兹", "一拍低音、两拍轻和弦。", [
      bass(0, .88), chord(1, .6), chord(2, .55, .73),
    ], [3, 4]],
    ["waltz-broken", "分解华尔兹", "第二、三拍依序展开上方和弦音。", [
      bass(0, 1.42), tone(.5, .45, 0), tone(1, .61, 1), tone(1.5, .44, 2), chord(2, .67, .7),
    ], [3, 4]],
    ["waltz-lyrical", "抒情三拍", "开头延长，第三拍的高音轻轻收束。", [
      bass(0, 1.2), fifth(1.5, .67), chord(0, 1.28, .9), tone(2, .5, 2), tone(2.5, .4, 1, .61),
    ], [3, 4]],
  ]),
  ...group("电子与氛围", "electronic", [
    ["electronic-stab", "电子反拍短刺", "四个反拍短和弦，适合与四踩底鼓配合。", [
      bass(0, .82), bass(2, .82), ...chords([.5, 1.5, 2.5, 3.5], .22, .92),
    ]],
    ["electronic-supersaw", "超级锯齿铺和弦", "强拍饱满铺开，反拍再次推起。", [
      bass(0, 1.6), octave(2, 1.7), chord(0, 1.35, 1), chord(1.5, .46, .92),
      chord(2, .89, .96), chord(3, .9, .87),
    ]],
    ["electronic-arp", "明亮十六分琶音", "十六分的两组音型适合脉冲合成器。", [
      bass(0, 1.7), octave(2, 1.7), ...arpeggio([0, 2, 4, 2, 1, 3, 5, 3, 0, 3, 4, 3, 1, 2, 5, 2], .25, .22),
    ]],
  ]),
  ...group("电子与氛围", "lofi", [
    ["lofi-slouch", "松弛后拍", "轻微摇摆的和弦在低音之间浮动。", [
      bass(0, .9), fifth(2, .65), chord(.5, .65, .68), chord(1.5, .47, .63), chord(2.5, .7, .72),
    ], [4, 4], .68],
    ["lofi-dust", "磁带短句", "开头长和弦，末尾散落两个轻音。", [
      bass(0, 1.4), chord(0, 1.2, .7), octave(2.25, .65), tone(2.75, .44, 2, .62), tone(3.5, .34, 1, .57),
    ], [4, 4], .38],
    ["lofi-reply", "稀疏应答", "稀疏的强弱对照，为旋律留足空隙。", [
      bass(0, .65), chord(.25, .9, .75), fifth(1.5, .56), tone(2.5, .53, 3, .62), chord(3.25, .62, .64),
    ], [4, 4], .45],
  ]),
  ...group("古典与配乐", "cinematic", [
    ["cinematic-bed", "电影琶音铺底", "长低音之上逐步展开并回落。", [
      bass(0, 3.85), ...arpeggio([0, 1, 2, 3, 4, 3, 2, 1], .5, .5, .68),
    ]],
    ["cinematic-swell", "宽阔上行", "第二小拍开始叠加逐步上升的上方声部。", [
      bass(0, 3.9), chord(0, 1.8, .66), tone(.75, 1.2, 1, .72), tone(1.5, 1.25, 2, .78),
      tone(2.5, 1.3, 4, .88), octave(3, .92),
    ]],
    ["cinematic-compound", "六八拍漂浮", "复拍分解在末组擦过高八度。", [
      bass(0, 2.9), ...arpeggio([0, 1, 3, 2, 4, 2], .5, .49, .66),
    ], [6, 8]],
  ]),
];
