# Scope 3D

A rotating 3D oscilloscope for Winamp. The live waveform runs along the front edge, and older traces slide back behind it as a scrolling history.

![Lines, Ridges, Wireframe and Solid styles](images/styles.png)

## Install

1. Download [`Scope3D.zip`](https://github.com/Blyzz616/Winamp-Vis/raw/main/download/Scope3D.zip) (v1.4.0) and unzip it.
2. Close Winamp and copy `vis_scope3d.dll` into its `Plugins` folder, usually `C:\Program Files (x86)\Winamp\Plugins`.
3. Start Winamp, press `Ctrl+K`, select **Scope 3D** and click Start.

The DLL is unsigned, so Windows may warn about it. You can build it yourself instead (below).

## Controls

| Input | Action |
|---|---|
| Right-click | Style, colour, history, rotation, wave height, fall-off |
| Drag | Rotate the view |
| Mouse wheel | Zoom |
| Space, or Winamp's Prev / Next | Step through the looks |
| Winamp's Random | Change the look every 20 seconds |
| Double-click | Fullscreen (`Esc` to leave) |

## Options

- **Style:** Lines, Ridges, Wireframe, Solid, Points, Terrain, Mesh
- **Colour:** Green phosphor, Amber, Ice, Fire, Rainbow
- **History:** 1.5, 3 or 6 seconds
- **Fall-off:** how quickly old peaks sink. Height follows `ln(1 + k*h) / k`, with `k` growing as a trace ages, so beats drop fast and ripples linger.

Fall-off at Off, Gentle, Medium and Strong:

![Fall-off settings compared](images/falloff.png)

Points style (Lines at top left for comparison):

![Points style in five colours](images/points.png)

Terrain style, which joins each point to its four neighbours:

![Terrain style in four colours](images/terrain.png)

Mesh style, an open grid you can see through:

![Mesh style in four colours](images/mesh.png)

## Build

One C file, Win32 and OpenGL 1.1, no other dependencies. Winamp is 32-bit, so the DLL must be too. On Debian or Ubuntu:

```sh
sudo apt install gcc-mingw-w64-i686
./build.sh
```

## Compatibility

Written for Winamp 2.x and 5.x. It embeds in Winamp's own visualizer window on 2.9 and later, and opens its own window on older versions. Tested so far under 32-bit Wine with a mock Winamp host.

Not affiliated with Winamp or its owners.

## License

[MIT](LICENSE). Free to use, change and share. Keep the copyright notice with any copy.
