# Beat Journal

*Beat ~~My~~ Saber Journal and by saber I mean my peanuts...*

Beat Journal keeps your Beat Saber play history on your Quest. Select a song in Solo to see your best results, progression, and individual attempts. The mod works offline and uses local files for all history and settings.

## Installation

1. Use a Scotland2-patched copy of Beat Saber **1.45.3_30054** on standalone Meta Quest.
2. Install the matching core mods and BSML 0.6.5 for that Beat Saber build.
3. Import `BeatJournal-0.1.2.qmod` in Quest Patcher and start Beat Saber.

## Using the journal

- Select a song, difficulty, and characteristic in Solo. Each combination and map revision has its own history. Custom maps use the version hash from the level ID. Official maps use the game's level version.
- Use **Attempts** and **Progress** in the right-side panel to sort the table, switch the graph metric, or open an attempt for its saved stats. **Leaderboard** returns to the stock panel.
- Open **Beat Journal** in **Mod Settings** to choose summary stats, history columns and their order, sorting, the comparison metric, graph settings, visible attempt types, and post-level stats. Use **Restore defaults** to reset your settings.
- A cleared run's results can show changes against the previous comparable attempt and the best comparable result that existed before the run.
- Turn on **Mod Settings → Beat Journal → Summary → Combine Misses + Bad Cuts** to show both counts in one column. For example, `1 + 2` means one missed note and two bad cuts.

## How stats are calculated

**Accuracy** divides the game's multiplied gameplay score by the scoring model's maximum multiplied score for the map. The original results score includes any game modifier adjustments. **Clear Rate** divides successfully cut scoring objects by the map's cuttable scoring-object count. Chains and arcs follow the game's scoring definitions. Bombs and non-scoring objects are excluded from the Clear Rate count. An incomplete attempt's song progress is tracked separately.

Standard clears and clears with only **No Fail** share personal bests, comparisons, and progression by default. Turn on **Mod Settings → Beat Journal → History → Separate No Fail** to keep them in separate groups. The summary and graph then open on the group of your most recent comparable clear. When both groups have attempts, select the group beside the song name to switch. Accuracy uses the raw score. The Score metric uses the game score, including any No Fail penalty. The journal also records failed, quit, restarted, and practice attempts when the game supplies a result. Quit and restart attempts that end mid-song are marked abandoned. Percentage changes are shown in percentage points.

## Local storage

```text
/sdcard/ModData/com.beatgames.beatsaber/Mods/BeatJournal/
```

Back up this directory after closing the game. Versioned, checksummed TSV records are stored individually by map and attempt. Writes use a temporary file and atomic replacement. Invalid records are skipped independently, and interrupted temporary files are ignored. The reader also supports the earlier checksum-free format. Keep the directory layout intact when restoring a backup.

## Build

Use PowerShell 7 on Windows, [QPM](https://github.com/QuestPackageManager/QPM.CLI), CMake with Ninja, and Android NDK `29.0.14206865+preview-0`. The build pins the `4503.0.0` native headers in `qpm.json` and targets Android ARM64.

```powershell
qpm restore
./Build.ps1
```

The QMOD is written to `dist/`. Use the `-QpmCache`, `-Ndk`, and `-Sdk` options if your tools are installed outside the defaults. For the standalone history tests, configure CMake with a host C++23 compiler, build, and run CTest.

## Limitations

- Per-hand accuracy is unavailable in the captured result data.
- Closing the app or losing power mid-song can prevent the game from delivering a result. In-progress attempts are recorded once the game finalizes them.
- Journal capture covers the standard single-player transition. Campaign and multiplayer use separate results paths.
- Historical data begins with the first attempt after installing the mod.

## Credits

The project was informed by [LocalLeaderboard-PC](https://github.com/speecil/LocalLeaderboard-PC), [SongPlayHistoryContinued](https://github.com/Shadnix-was-taken/BeatSaber-SongPlayHistoryContinued), [RecentlyPlayed](https://github.com/Tatenshi/RecentlyPlayed), and [ImageCoverExpander](https://github.com/vcmikuu/ImageCoverExpander/). [BeatLeader Quest](https://github.com/BeatLeader/beatleader-qmod) provided a reference for the Quest gameplay lifecycle.

Beat Journal's source is MIT-licensed. It uses the Scotland2 loader, bs-cordl, beatsaber-hook, custom-types, Paper, and Quest BSML. These projects retain their own licenses.
