# myosotis-server

Play Limbus Company on your own computer, with your own save. Based on FurinaLC. For a bigger
project, see [OpenLethe](https://github.com/LEAGUE-OF-NINE/OpenLethe/)
([Discord](https://discord.com/invite/XjsaUNwU)).

**[Discord](https://discord.gg/bZYeBAWdxH)**

## Install

1. Install Limbus through Steam and start it once.
2. **Windows:** download and double-click
   [get-limbus.cmd](https://github.com/paladiga484/myosotis-server/releases/latest/download/get-limbus.cmd).
   **Linux:** `sh -c "$(curl -fsSL https://github.com/paladiga484/myosotis-server/releases/latest/download/get-limbus.sh)"`
3. Press **Play** (Windows) or type `limbus` (Linux). Run step 2 again to update.

Your Steam game files are never changed.

Custom IDs and new characters come built in ([limbus-skins](https://github.com/paladiga484/limbus-skins)).

<details>
<summary>Screenshots</summary>

| | |
|---|---|
| ![1](.screenshots/20260814013526_1.jpg) | ![2](.screenshots/20260814013534_1.jpg) |
| ![3](.screenshots/20260814013542_1.jpg) | ![4](.screenshots/20260814013701_1.jpg) |
| ![5](.screenshots/20260814013919_1.jpg) | ![6](.screenshots/20260814014040_1.jpg) |

</details>

## What works

- **Works:** your save, every identity at any level, gacha, teams, cosmetics, stories, Mirror
  Dungeon, the mod menu.
- **Plays, no rewards yet:** story stages, EXP Luxcavation, Refraction Railway.
- **Not yet:** Boss Raids, Mirror Dungeon shops and crafting, event rewards.

## Playing with friends

Each person keeps their own save. Connect with [Tailscale](https://tailscale.com) (never open
a port on your router), then use the app's "A friend's server" card, or on Linux:
`./play.sh friend <their Tailscale address> <token>`.

<details>
<summary>In-game coupon commands</summary>

| Type this | It does |
| :--- | :--- |
| `RESET` | start your save over |
| `SYNC` | add new game items |
| `P10101L50G4` | identity 10101 to level 50, uptie 4 |
| `E20101G4` | E.G.O. 20101 to uptie 4 |
| `I11C100` | 100 of item 11 |
| `U1L100S100` | your level and stamina |

</details>

## Build it yourself

Install the .NET 11 SDK, then run `dotnet run --project Server -c Release`.

MIT license.
