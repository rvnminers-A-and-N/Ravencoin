# Network colours

Every network but mainnet has its own colours, so that a window, an icon or a screenshot of testnet, regtest or
devnet can't be taken for mainnet. Colour is never the only sign: on those networks a strip on top of the main
window, the splash screen and the About box says the name of the network and that its coins have no value, and the
window title and the tray tool tip carry the tag (`[testnet]`, `[regtest]`, `[devnet]`).

The one table is `network_colors` in `src/qt/networkstyle.cpp`; `src/qt/test/networkstyletests.cpp` checks it.
Other programs (the Android app, Sisyphus) should take the same values from here.

## How the colours are made

* **Icon:** the mainnet icon with every pixel's hue turned by the *hue shift* (degrees, round the wheel) and its
  saturation lowered by 30 (of 255). Greys stay grey.
* **Strip:** the *strip* colour as background, white text, bold. Light and dark mode have their own background;
  both meet at least 4.5:1 against white (WCAG AA for normal text).
* **Tool bar:** the vertical gradient of the left tool bar, top to bottom, in place of the mainnet blue. Every tool
  bar text colour (not selected, selected, hover) meets at least 4.5:1 on both ends.

The shifts are spread evenly round the wheel from mainnet: testnet 90, regtest 180, devnet 270 degrees. Regtest is
moved where 180 degrees would make a network's icon look like the *other* chain's mainnet icon:

* Ravencoin's raven is orange (hue 0 to 30) and blue (230); Evrmore's icon is cyan (190).
* Ravencoin regtest at 180 turns the raven's orange to 180 to 210, Evrmore's cyan. It is at **225** instead.
* Evrmore regtest at 180 turns the cyan to 10, Ravencoin's orange. It is at **135** instead (pink, 325).

The test counts the coloured pixels of each network's icon within 20 degrees of the other chain's mainnet hues and
fails above a tenth; at 180 the share is 45 % (Ravencoin) and 100 % (Evrmore).

## Ravencoin

| Network | Hue shift | Strip, light | Strip, dark | Tool bar light (top, bottom) | Tool bar dark (top, bottom) |
|---|---|---|---|---|---|
| main | 0 | none | none | `#4560b8`, `#384192` | `#1e2636`, `#0b1018` |
| test | 90 | `#3d8017` | `#345f1c` | `#a43d88`, `#92387a` | `#361e30`, `#180b15` |
| regtest | 225 | `#2235c3` | `#222c77` | `#4a6e29`, `#4a6d2a` | `#2a361e`, `#11180b` |
| devnet | 270 | `#8822c3` | `#582277` | `#2b723d`, `#2b713e` | `#1e3624`, `#0b180e` |

The strip takes the hue of the raven's orange turned by the shift (testnet green, regtest blue, devnet purple); the
tool bar takes the hue of its blue turned by the shift, as the icon's two colours turn.

## Evrmore

| Network | Hue shift | Strip, light | Strip, dark | Tool bar light (top, bottom) | Tool bar dark (top, bottom) |
|---|---|---|---|---|---|
| main | 0 | none | none | `#4560b8`, `#384192` | `#1e2636`, `#0b1018` |
| test | 90 | `#8e22c3` | `#5b2277` | `#8d43b2`, `#743892` | `#2e1e36`, `#140b18` |
| regtest | 135 | `#c32280` | `#772254` | `#a53e7a`, `#92386c` | `#361e2c`, `#180b13` |
| devnet | 270 | `#3a8017` | `#325f1c` | `#41702a`, `#416f2b` | `#26361e`, `#0f180b` |

Evrmore's icon has one colour, so the strip and the tool bar both take its cyan turned by the shift (testnet
purple, regtest pink, devnet green).

## Text

`<Network>: coins have no value`, for example `Testnet: coins have no value`. In the Qt wallet the strip's object
name is `networkStrip` and its accessible name is the same text, for screen readers and scripted tests.
