# Windows media provider

Run **Media.exe --run SESSION_DIR --parent PID**. A single helper serves all currently visible consumers. The runtime owns the session directory. A standalone device picker can call **Media.exe --devices** for a JSON array of render endpoint IDs and names.

The parent writes UTF-8 **demand.json** and atomically replaces it on changes.

| Field | Behavior |
|---|---|
| media, lyrics, visualizer | Independent Boolean demands. The Windows media subscription is shared by media and lyrics consumers. Capture starts with visualizer demand. |
| preferredSource | Windows media session's source app ID. An empty value follows a playing session, using the Windows active player to break ties. A pinned player stays selected when another app starts playing. |
| online | Allow network lyric lookups. Defaults to true. Turn this off to use local files and the verified cache exclusively. |
| lyricProviders | The online lyric services that may be asked: any of `lrclib`, `netease`, `qqmusic`, `kugou`, `amll`, `lyricsovh`, `liriqo`. Missing or null asks all of them. An explicit list is kept as chosen; an empty array asks none. Forwarded from the profile key of the same name. |
| device | Render endpoint ID. Empty follows the current multimedia output. |
| fps | 30 by default, or 60. |
| gain, smoothing | Visualization sensitivity (0.25–4) and frequency-band decay (0–0.95). |

**state.json** changes at media events, lyric cue boundaries, and provider status changes. It includes title, artist, album, source, available sources, playing, duration and position in seconds, artwork file, previous/current/next lyrics, plainLyrics, lyricSource, lyricMode, lyricStatus, lyricTiming (`word`, `line`, `estimated` or `none`), cueStart, cueEnd, cueMarks, lyricGap, following, offsetMs, and audioStatus. The position is a snapshot. The provider schedules cue boundaries from the Windows timeline.

**command.json** accepts a unique id and action. Supported actions include playpause, previous, next, retry, reconnectPlayer, retryLyrics, stop, offset, and importLrc. ReconnectPlayer recreates the Windows player subscription. Offset value is a signed millisecond count. Import value is the chosen local LRC, SRT or WebVTT path. The inspector binds imports, offsets and lyric retries to the selected recording so a track switch cancels a pending change.

Visualization frames use a 256-byte named mapping **Local\DesktopStudio.Audio.PID**. A 32-bit sequence at offset 0 is odd during writes. Copy the 32 band bytes at offset 4 and 128 waveform bytes at offset 36. Consume the frame when both sequence reads match an even value. Silence maps to band 0 and waveform 128. Audio samples remain in memory. Reopen the mapping after the worker PID changes.

## Live lyrics

**Privacy.** An online lookup sends the playing track's artist, title, album and length to each online service that is turned on. By default every service is on: LRCLIB (lrclib.net), NetEase (music.163.com), QQ Music (c.y.qq.com), Kugou (lyrics.kugou.com), lyrics.ovh (api.lyrics.ovh), the Apple catalog with the AMLL database (itunes.apple.com, raw.githubusercontent.com) and the LiriQo gateway (api.liriqo-alfarrizi.my.id, a personally run service that forwards the query to further catalogs). Each can be turned off in Studio's lyrics settings, which list the services that receive the track. Requests are never sent to a host of a service that is turned off. Requests carry the generic User-Agent `DesktopStudio-Lyrics` and no cookies; QQ Music's lyric endpoint additionally needs its own site, `https://y.qq.com/`, as the Referer.

**Timing levels.** Results are ranked word-timed (LRCLIB `lyricsfile`, NetEase YRC, Kugou KRC, AMLL TTML word spans, enhanced LRC) above line-synced LRC above plain text. A word-timed result ends the lookup. A line-synced result is kept while the other first-round services get 2.5 seconds to offer word timing. Plain text never replaces a timed result and is shown untimed (or spread over the track as estimated timing) instead of "no lyrics". Word timing is stored as enhanced LRC and published as `cueMarks` (pairs of character offset and seconds). Without marks the widget fills the whole line at a singing pace.

The desktop widget shows the current and upcoming lines against the selected player’s Windows timeline. During an intro or a gap it shows the upcoming lyric. A player that supplies metadata without a playback position can still show the verified transcript. Untimed text stays untimed. The inspector shows the source, the lookup status and a retry action when available.

| Source | How Desktop Studio uses it |
|---|---|
| Imported files | **Import timed lyrics…** binds an LRC, SRT or WebVTT file to the current recording. An explicit import takes precedence. Existing artist/title LRC imports continue to work. |
| Local sidecars | Place `Artist - Title.lrc`, `.srt` or `.vtt` in `%LOCALAPPDATA%\DesktopStudio\Lyrics\Sidecars`. Supplied metadata must agree with the player. |
| Verified cache | An accepted result can be replayed offline. Old LRCLIB cache entries are checked for a matching identity and usable lyrics. Empty or failed lookups can be retried. |
| OpenSubsonic (optional) | Set `DESKTOPSTUDIO_SUBSONIC_URL` to the HTTPS base URL and `DESKTOPSTUDIO_SUBSONIC_API_KEY` to a server-issued API key in the runtime’s environment. Restart Desktop Studio to pick up changes. The resolver searches the library and requests structured lyrics by the verified song ID. [OpenSubsonic](https://opensubsonic.github.io/docs/endpoints/getlyricsbysongid/) |
| LRCLIB | Exact lookup uses album and duration when available, then searches by artist, title and release. Later searches can use cleaned player metadata and broader queries. Every result goes through the same recording check. [LRCLIB API](https://lrclib.net/docs) |
| NetEase Cloud Music | Searches the public catalog directly, so it keeps working when the LiriQo gateway is slow. Uses the word-timed YRC transcript when NetEase has one, else the LRC. Credit rows are removed. The listed artists, album and millisecond duration must pass the recording check. |
| QQ Music | Searches the public catalog and downloads the line-timed LRC by song ID. The word-timed QRC needs a proprietary decryption and is not used. |
| Kugou | Searches by artist, title and duration, then downloads the chosen word-timed KRC, falling back to the LRC. Some Kugou transcripts drop accented letters, so it runs after the curated sources. |
| LiriQo | The gateway searches up to 11 upstream catalogs, including NetEase, Musixmatch, Apple Music, QQ Music and YouTube Music. The widget credits the upstream returned with the lyrics. The fast lookup favors latency. A full lookup can try additional sources when earlier steps produce no timed match and time remains. [LiriQo providers](https://github.com/AlFarrizi-Studio/LiriQo#-providers) |
| lyrics.ovh | Plain text by artist and title, asked only when no other service returned lyrics. It cannot confirm the album or length, so its text is never timed. |
| AMLL | Looks up the recording in the regional Apple catalog, with a US storefront fallback. The song ID, artist and title must match the community TTML document. [AMLL timed lyrics](https://github.com/amll-dev/amll-ttml-db) |

The resolver compares title, artist, featured credits, version labels, album and duration when available. Remaster labels ("- Remastered 2011", "(2009 Remaster)") name the original recording. A live or acoustic edition that no service has timed shows the studio recording's text from LRCLIB, untimed. It tolerates four seconds of catalog rounding and prefers the closest length. A tied result leaves the other providers eligible. A corroborated catalog release can resolve a Spotify tie. On a shortened timeline, matching release text can still be shown when timing cannot be verified. **Multiple recordings match** remains available when the search cannot establish a release or a reliable transcript. If the player later supplies a duration, the widget checks again. Synced lyrics take priority over plain text. Lookups stop on a verified timed match, respect provider rate limits, and cancel on a song change.

With crossfade enabled, Spotify shortens the published timeline of the playing track by the crossfade length about a second after it starts, for example 117.242 s to 105.242 s with a 12-second crossfade. Playback position still follows the full recording. When the same track's timeline shrinks by a whole number of seconds (1–18), the helper keeps the length it reported first. The lookup and verified lyrics stay in place.

Spotify can publish a seekable window shorter than the released recording. After an ordinary lookup misses, Desktop Studio checks the Apple catalog for an unambiguous release with matching title, lead artist, album and fractional-second timing. It accepts an upstream lyric only when the full artist credits, album and recording duration agree with that release, and saves the catalog evidence for offline replay. The Windows timeline still drives lyric timing. A provider response that contains only composer credits leaves the widget in its no-match state.

### Coverage and diagnostics

`Media.exe --coverage` lists the fallback paths by kind. There are eight independent online sources: LRCLIB, NetEase, QQ Music, Kugou, the LiriQo gateway, AMLL, lyrics.ovh and an optional OpenSubsonic server. There are five local sources: an imported file, a legacy import, sidecars, the verified cache and the legacy cache. There are 19 alternate queries and storefront retries against those sources. Upstreams reached only through LiriQo count once, as the gateway. A lookup may spend up to 28 HTTP requests within 24 seconds.

`Media.exe --lookup <new-empty-directory> <artist> <title> [album] [seconds] [--spotify]` resolves one recording. It prints every path tried with its outcome and request count, then the lyrics the widget would show. Use a new directory each time so an earlier cache cannot answer. Example: `Media.exe --lookup C:\Temp\hate1 ThxSoMch Hate. Hate. 122 --spotify`.

Run `Media.exe --self-test` for offline matching, parser, provider, cache, presentation and audio tests. Run `Media.exe --verify-public-lyrics <new-empty-directory>` for live edition checks and offline replay of the resulting cache. `Media.exe --survey media\lyric-survey-tracks.tsv [--delay=ms]` asks every service on its own and then the whole chain for each listed track, pausing between lookups, and prints the timing level found and the hit rate per service. `Media.exe --verify-public-fallbacks` checks a real timed transcript from each of LiriQo and AMLL. The selected player must publish a Windows media session for the helper to read its title and playback position. [Windows media sessions](https://learn.microsoft.com/en-us/uwp/api/windows.media.control.globalsystemmediatransportcontrolssessionmanager) · [WASAPI loopback](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording)

