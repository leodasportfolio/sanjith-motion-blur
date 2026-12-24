# Sanjith Motion Blur

A motion blur effect for Adobe Premiere Pro on Mac. It tracks how things move between frames and blurs them along that path, so fast shots and speed ramps look natural.

![How to use Sanjith Motion Blur](docs/demo.webp)

*Real footage, sped up and blurred with the plugin's own engine at Blur Amt 0.70. The Premiere screens are drawn to keep the steps clear. [Watch it as a video](docs/demo.mp4).*

## What you need

- A Mac on macOS 12 or later (Apple Silicon or Intel)
- Adobe Premiere Pro

Built and tested on Apple Silicon with Premiere Pro 2027. Intel Macs and older versions are untested. There is no Windows version.

## Install

1. Quit Premiere Pro.
2. Open **Terminal** and paste this:

   ```bash
   curl -fsSL https://github.com/leodasportfolio/sanjith-motion-blur/archive/refs/heads/main.tar.gz | tar xz -C /tmp && bash /tmp/sanjith-motion-blur-main/install.sh
   ```

3. Open Premiere Pro. The effect is in **Effects > Video Effects > Sanjith**.

It installs for your user only and doesn't change Premiere itself.

## How to use it

1. Add your speed ramp to the clip.
2. Put an **Adjustment Layer** on the track above it.
3. Drag **Sanjith Motion Blur** onto the Adjustment Layer.
4. In **Effect Controls**, set **Main_BG: Blur Amt**.
5. Choose **Sequence > Render In to Out**, then play it back.

**Why an Adjustment Layer?** If you put the effect straight on a sped-up clip, Premiere gives it the original-speed frames, so the blur comes out too weak.

**Only want blur on the fast part?** Trim the Adjustment Layer to cover just that part. The rest stays sharp.

## Main controls

| Control | What it does | Default |
|---|---|---|
| Main_BG: Blur Amt | How much blur. Negative values remove blur. | 0.50 |
| Main_BG: Sensitivity | How closely it follows movement. | 70 |
| Track Frame | Which neighbouring frame to compare: Auto, Previous or Next. Try Previous or Next if blur drops out at a cut. | Auto |
| Display | Shows the result, the original, or the motion it found. | Color Src Blurred |
| Use GPU | Uses your graphics chip for speed. | On |

There are also controls for blurring the foreground and background separately with a matte, up to 12 track points, 360 video, and motion vectors from a 3D render.

## Known limits

- It can soften the picture slightly even at 0, so keep it off shots that don't need it.
- It guesses motion from the picture. Very fast moves, or things crossing in front of each other, can smear.

## Uninstall

Delete `Sanjith Motion Blur.plugin` from:

```
~/Library/Application Support/Adobe/Common/Plug-ins/7.0/MediaCore
```

## Build it yourself

You need Xcode Command Line Tools and Adobe's After Effects SDK, which isn't included here. Download it from Adobe, put it at `sdk/AfterEffectsSDK`, then run:

```bash
./build.sh install
```

## Credits

Made by [Sanjith Kumaar](https://sanjithuiux.design), built with Claude Code.

The control layout follows RE:Vision Effects' ReelSmart Motion Blur (RSMB). This is a separate project with its own code, and isn't connected to or endorsed by RE:Vision Effects or Adobe.

Demo footage: [French Enduro Championship, 2018](https://commons.wikimedia.org/wiki/File:4e_Manche_du_Championnat_de_France_d%27Enduro_24MX%2C_les_21_et_22_juillet_2018_%C3%A0_Moirans-en-Montagne_%28Jura%29.webm) by Benoît Prieur, CC0.

[MIT License](LICENSE)
