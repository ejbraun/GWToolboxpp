# SCTracker

Enable **SCTracker** in Toolbox Settings and configure it under **Settings → Third Party Integrations**.
It starts disabled. SCTracker adds party composition and run outcomes to the timing data collected
by Toolbox’s Objective Timer. It can sync these records with [gwsctracker.com](https://gwsctracker.com).

## What it does

- Captures who was in the party (players/heroes/henchmen, professions, death count) and how each
  tracked explorable-area run ended (`wipe`/`resign`/`completed`/`unknown`).
- Currently tracks **The Underworld** (8-man), **The Fissure of Woe** (any party size from solo
  to 8-man), **Domain of Anguish** (8-man) and every **Eye of the North dungeon** GWToolboxdll's
  Objective Timer follows (any party size 1-8, all-human, role-less — Catacombs of Kathandrax,
  Cathedral of Flames, Frostmaw's Burrows, Slavers' Exile, and the rest) — the maps/sizes the
  backend has configs for. Other instances GWToolboxdll's Objective Timer tracks (more elite
  areas, ToPK) plus random missions/vanquishes are skipped entirely.
- A **multi-level dungeon run is one run**: the party is captured once on the entry level and the
  run is published under the entry-level map id, spanning every `Level 1..N` instance. Deaths,
  wipe and resign accumulate across levels; the portal between levels doesn't end the run. A
  1-level dungeon and Slavers' Exile (only its final level is timed) are single-instance, like DoA.
- Periodically reads its own local log and GWToolboxdll's `ObjectiveTimerRuns_*.json`, and publishes
  the combined party + objective payload for each run to the backend, machine-key authenticated.
  Only real-player parties matching a supported size (8 for the Underworld and Domain of Anguish;
  1–8 for the Fissure of Woe and every dungeon) are published; anything else — including a dungeon
  low-man run padded out with heroes/henchmen, and the solo Ebony Citadel of Mallyx challenge that
  shares Domain of Anguish's map id — is dropped from the sync queue without an upload attempt.
  Runs with no role composition (Domain of Anguish, every dungeon, and every FoW run except the
  2-person duo) get a post-run vote that credits/blames a character by name instead of a role.

## Files written (in your `Documents\GWToolboxpp\<computer>\` folder)

- `runs\PartyLog_YYYY-MM-DD.json` — local record of every tracked run, keyed by UTC start time so it
  can be joined against GWToolboxdll's own `runs\ObjectiveTimerRuns_*.json`. This is the durable
  record; it's written regardless of whether backend sync is configured or succeeds.
- `SCTracker.log` — one line per failed publish attempt (HTTP status + truncated response body).
  This separate log keeps the existing troubleshooting path.

## Settings

The first launch imports the old machine key and sync position into GWTBExtended.json even if
SCTracker stays disabled. Treat that file as private. Enabling SCTracker with a saved key resumes
sync. Leave **Machine Key** blank to keep runs local. Keys are registered per machine on gwsctracker.com.

The backend base URL (`gwsctracker.com`) is hardcoded; there's no user-facing option for it.
