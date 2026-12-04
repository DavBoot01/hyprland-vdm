# A wallpaper per desktop

hyprland-vdm does not set wallpapers itself: it says which wallpaper each output should have, and a script applies it with the wallpaper tool you use. `vdm-wallpaper.sh` is an example for [hyprpaper](https://github.com/hyprwm/hyprpaper). It is outside the plugin and its tests: copy it and change it as you need.

## Declaring the wallpapers

```lua
local vdm = hl.plugin.vdm

vdm.desktops{
    names = { "Web", "Code", "Chat" },
    wallpaper = "~/Pictures/Wallpapers/default.jpg", -- every desktop, and static slots
}
vdm.desktop(2, { wallpaper = "~/Pictures/Wallpapers/code.jpg" })
```

At runtime: `hyprctl vdctl desktop current set wallpaper=~/Pictures/Wallpapers/night.jpg`, until the next reload.

## Running the script

It needs `hyprctl`, `jq`, `socat` and hyprpaper 0.8 or later (wallpapers are set without `preload`). Copy it to `~/.config/hypr/scripts/` and start it after hyprpaper:

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd("hyprpaper")
    hl.exec_cmd("~/.config/hypr/scripts/vdm-wallpaper.sh")
end)
```

It reads `vdstatus` once, then follows the `vdm.wallpapers` event on socket2. Each event lists every managed output with the wallpaper of the desktop it shows, so the script keeps no state but what it set last, and sets only the outputs whose wallpaper changed.

Outputs with no declared wallpaper are left alone. Set `VDM_WALLPAPER_DEFAULT` to give them one.

## With other scripts

A script that changes wallpapers on its own (a slideshow, a random wallpaper at login) must leave the outputs that have a declared wallpaper alone, or the two take turns. Declare no wallpaper for the desktops it should handle.

## Another wallpaper tool

Change the line with `hyprctl hyprpaper wallpaper` in `apply`: for example `swww img -o "$connector" "$wallpaper"`, or `awww` with the same arguments.
