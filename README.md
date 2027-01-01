<img height="400px" alt="image" src="https://github.com/user-attachments/assets/90e77976-c905-4e42-a933-47b7af6c08c0" />

# HLTB QuestLamp

**A native PlayStation 5 game information and statistics overlay.**

HLTB QuestLamp brings game completion estimates, playtime context, and trophy
progress information into the PS5 home-screen experience. It integrates with
the native ShellUI interface instead of relying on an external PC application,
proxy, or companion service.

The project combines a native renderer, an installed-game catalog, background
data collection, persistent caching, and a resident payload supervisor.

<img height="300px" alt="image" src="https://github.com/user-attachments/assets/44ca86a2-d311-49c1-bcb7-133447e2e4a9" />

## Features

### The overlay card

Highlighting a game on the home screen shows:

- HowLongToBeat estimates: Main Story, Main + Extra and Completionist.
- Your own play time.
- A loading pill aligned with the game card while the selected game's uncached
  HLTB lookup is pending.
- Trophies earned out of the total, with a progress bar. The percentage is
  weighted by trophy grade (bronze 15, silver 30, gold 90; platinum not
  counted), falling back to a simple count if grades cannot be read.
- Earned platinum, gold, silver and bronze trophies, each in its own colour.

Lookups use game titles and run directly from the console over verified HTTPS.
No PC proxy, account, or API key is required. Results are cached on the console,
so known games appear without waiting for the network. Entries older than seven
days are refreshed in the background.

### Native PS5 integration

- Renders information inside the native `SceShellUI` environment.
- Uses native PlayStation UI components rather than an external overlay window.
- Supports games with and without a visible Time played control.
- Keeps the game title and original played-time interface intact.
- Uses a shared metrics panel and updates it as the selected game changes.
- Tracks native UI objects with bounded resource ownership and cleanup.

### Dashboard tile (Phase 2)

An optional installer adds a QuestLamp tile. Highlighting it displays a
read-only dashboard with:

- **Continue Playing**: the most recently played installed game with local
  playtime data, alongside its recorded playtime and cached Main Story estimate
  when available.
- **Almost There**: up to three installed games with earned trophies, ranked by
  trophy progress; completed games and games with no earned trophies are
  omitted.
- **Recently Deleted**: up to three previously played titles no longer marked
  installed in the console's home-screen database, ordered by most recent play
  and shown with their recorded playtime.

The dashboard reads the local playtime and trophy exports; it does not make
network requests. Deleted-game history is shown only when the app database
provides a title name and install status; otherwise the section says it is
unavailable rather than guessing from leftover metadata. Missing local data is
shown as unavailable or "No data yet." The dashboard is a compact, solid card
on the open right side of the game hub: Continue Playing spans the top, with
Almost There and Recently Deleted in columns beneath it. Its 1120×335 bounds
at (760,350) keep it to the right of the tile title, Friends Who Play panel,
and game actions visible in the console layout. It attaches to the active
AppScene rather than the outer ShellUI scene. The card uses a dark slate
background, cool-gray text, and teal section accents; it does not dim the rest
of the screen. Highlighting another game dismisses it. The
dashboard tile's launch behavior is still a placeholder and must not be tested
by launching it.

### Game catalog and statistics

QuestLamp includes a console-side catalog pipeline and supporting statistics
components.

- Discovers installed PS4 and PS5 game metadata.
- Reads relevant application metadata and maps concept identifiers and title
  aliases to game records.
- Exports catalog information for the ShellUI renderer.
- Includes local playtime/statistics and trophy-data processing components.
- Keeps catalog and statistics work separate from native UI rendering.

The availability and completeness of individual statistics depend on the
console data available to the payload.

### Runtime supervision and Rest Mode

The payload stays resident as `questlamp.elf` and shows a "QuestLamp loaded"
notification once the overlay is installed. Only one copy runs at a time.

Rest Mode can restart ShellUI. The supervisor detects the new process, waits for
it to settle, and installs the overlay again. If the system refuses the attach,
it retries. Background lookups pause around sleep and wake, using clock gaps
and, in the overlay, the system state flag, following
[HearBridge-PS5](https://github.com/X-F1REBALL-X/HearBridge-PS5).

## How it works

QuestLamp is organized into several cooperating components:

| Component | Responsibility |
| --- | --- |
| `tools/inject_native.cpp` | Main payload, process discovery, injection and supervision |
| `tools/watcher.c` | Pre-fetching, cache refresh and catalog updates |
| `third_party/overlay-loader/` | ShellUI ELF loading and remote bootstrap |
| `src/playtime_native.c` | Native UI observation, selection tracking and metrics rendering |
| `src/hltb.c` | HowLongToBeat query construction, matching and formatting |
| `src/http_ps5.c` | Native HTTPS transport and certificate verification |
| `src/cache.c` | Persistent lookup cache |
| `src/rest.c`, `src/rest_sys.c` | Rest Mode and wake detection |
| `src/catalog.c` | Installed-game catalog handling |
| `src/catalog_appdb.c` | Application database metadata parsing |
| `src/catalog_snapshot.c` | Catalog snapshot storage |
| `src/mystats.c`, `src/mytrophies.cpp` | Statistics and trophy-data processing |

The main payload embeds the native renderer into a single ELF. On startup it
exports catalog data, locates ShellUI, installs the renderer and its hooks,
and starts runtime monitoring.

The renderer observes native UI updates, identifies the selected game, and
updates the metrics panel. Network requests run outside the UI thread. The
renderer uses cached results where available and applies completed lookups
through the native UI update path.

The supervisor is separate from the injected renderer. It monitors the
ShellUI process and can attempt to install the renderer again when a different
ShellUI process is discovered.

## Build

### Requirements

- Linux or macOS build environment.
- [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk).
- LLVM toolchain supplied or supported by the SDK.
- Python 3 for build and development utilities.
- A compatible PS5 payload loader for deployment.

The Makefile defaults to an SDK at `~/opt/ps5-payload-sdk`.

If your SDK is installed elsewhere, set its location:

```sh
export PS5_PAYLOAD_SDK="$HOME/opt/ps5-payload-sdk"
```

Build the project:

```sh
make
```

Run the host-side tests:

```sh
make test
```

Or build and test in one step:

```sh
make all test
```

The main output is:

```text
build/questlamp.elf
```

The separate query utility is:

```text
build/hltb-query.elf
```

The one-time dashboard tile installer is:

```text
build/install-tile.elf
```

## Installing and updating

Send `build/questlamp.elf` to your payload loader, after your jailbreak and other
payloads have loaded. It is a single file; nothing else needs to be copied.

**Restart the console before sending a new build.** The old overlay stays loaded
in ShellUI until then, and a second copy of the payload will not start.

### Testing the dashboard tile

Send `build/install-tile.elf` to the payload loader once, restart the console,
then load `build/questlamp.elf`. From the Media tab, highlight the QuestLamp tile
for about ten seconds, move to another media app, and return to QuestLamp.
Confirm that its dashboard appears with local game, trophy, and any available
deleted-game history, dismisses on the other app, and reappears on return. Also
confirm it still works after Rest Mode and wake. Do not launch the tile; its deep
link is intentionally a placeholder and launch behavior is not validated.
Console validation is still required for this phase. The installer refuses to
overwrite an existing app directory or dashboard ID file.

### Payload Manager

HLTB QuestLamp is available as a custom source in PS5 Payload Manager. Add this
catalog URL under **Settings > Manage Sources**:

```text
https://raw.githubusercontent.com/RDX-Sci01/ps5-questLamp/main/payloads.json
```

The catalog lists the main payload only. For normal play, load
`questlamp.elf`; it performs HLTB lookups as needed. Do not load
`hltb-query.elf` separately unless you want to test a standalone lookup or
troubleshoot HLTB/network access. It is an optional diagnostic utility, not
part of the overlay startup flow.

When publishing a release, update `payloads.json` with its version, versioned
release asset filename and URL, date, and SHA-256 checksum so Payload Manager
can detect and verify the update. Release ELF names follow
`<payload>_v<version>.elf`.

The Makefile can also send it for you:

```sh
make deploy PS5_HOST=<console-ip> PS5_PORT=9021
```

## Troubleshooting

Logs are written to `/system_tmp` on the console. Copy them off with an FTP
payload **before restarting**, since a restart may clear them.

| Log | What it shows |
| --- | --- |
| `hltb-supervisor.log` | ShellUI discovery, injection, attach errors |
| `hltb-native.log` | Overlay start-up, game selection, lookups |
| `hltb-watcher.log` | Background syncing, statistics and trophies |

```sh
curl -O ftp://<console-ip>:<ftp-port>/system_tmp/hltb-supervisor.log
```

- **"QuestLamp is already running"**: restart the console, then send the payload.
- **"QuestLamp failed to load"** or **"cannot attach to ShellUI yet"**: check
  `hltb-supervisor.log`. Refused attaches are retried automatically.
- **A game shows no estimates**: an HLTB lookup may still be pending, or the
  title may not match closely enough. The overlay shows N/A estimates while
  waiting and still shows play time and trophies when that local data is available.

## Compatibility and current status

This is experimental homebrew software. Native ShellUI integration depends on
firmware-specific managed metadata, native method layouts and instruction
sequences.

Firmware **10.xx** has been used for the documented rendering and game-switching
validation. Other firmware versions have not been exhaustively tested.

Current status:

- Rendering, game switching and recovery after Rest Mode have been confirmed on
  a console, but not across every firmware, sleep length or payload combination.
- Host-side tests cover parsing, cache and storage behaviour, rest logic, the
  renderer lifecycle and HTTP resource cleanup.
- HowLongToBeat data comes from an unofficial website interface, which may
  change.
- Filled shapes in solid colours have rendered as white on the console, so the
  trophy colours are applied to text.
- Network lookups use 15-second DNS, connect, send and receive timeouts, plus a
  60-second overall deadline checked between blocking HTTP operations.

Use this project at your own risk. Keep backups of important console data and
do not assume that behavior validated on one firmware applies to another.

## Development

Useful Makefile targets include:

| Target | Purpose |
| --- | --- |
| `make` | Build the main payload, query utility and tile installer |
| `make install-tile` | Build the one-time dashboard tile installer |
| `make test` | Run host-side tests |
| `make deploy` | Build and deploy the main payload |
| `make inject-probe` | Build and deploy an injection probe |
| `make inject-trace` | Install temporary native text tracing |
| `make remove-trace` | Remove temporary text tracing |
| `make inject-native` | Stage native renderer installation |
| `make enable-native` | Enable native annotations |
| `make disable-native` | Disable native annotations |
| `make remove-native` | Remove native hooks and annotations |
| `make replace-native` | Replace a staged native renderer |
| `make inspect-layout` | Run a one-shot native layout metadata probe |

Some targets are development and diagnostic tools rather than normal user
installation commands.

### Query utility

The query utility can be used to inspect a title lookup:

```sh
python3 tools/query.py 'ASTRO BOT' --host <console-ip>
```

It uses the cache first and performs a live lookup when no unexpired entry is
available.

### Stored data

Persistent HLTB cache data is stored under `/user/hltb`.

Firmware captures, local snapshots and generated build artifacts belong in
the ignored `build/` directory. They are not required to build the project.

## Project history and credits

HLTB QuestLamp evolved from the original
[ps5-hltb](https://github.com/heydemoura/ps5-hltb) project. Its scope and
implementation have since expanded to include native ShellUI rendering,
catalog and statistics components, lifecycle management and a resident
supervisor.

### Contributors

- [Copilot coding agent](https://github.com/apps/copilot-swe-agent)
  (`copilot-swe-agent[bot]`), co-author on implementation, tests and documentation.

The project also incorporates and builds upon work from:

- [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk)
- [ps5-payload-dev/shsrv](https://github.com/ps5-payload-dev/shsrv)
- [ps5-dualsense-overlay](https://github.com/erickdavestech/ps5-dualsense-overlay)
- [cJSON](https://github.com/DaveGamble/cJSON)
- [SQLite](https://sqlite.org)
- [HearBridge-PS5](https://github.com/X-F1REBALL-X/HearBridge-PS5) by X-F1REBALL-X
  (Rest Mode approach)

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for component versions,
licenses and attribution details.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
