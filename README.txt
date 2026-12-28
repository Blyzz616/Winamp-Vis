Scope 3D v1.4.0 - rotating 3D oscilloscope with scrolling history, for Winamp

INSTALL
 1. Close Winamp.
 2. Copy vis_scope3d.dll into Winamp's Plugins folder
    (usually C:\Program Files (x86)\Winamp\Plugins).
 3. Start Winamp, press Ctrl+K, pick "Scope 3D", click Start.

CONTROLS
 Right-click    style (lines, ridges, wireframe, solid, points,
                terrain, mesh), colour,
                history length, rotation, wave height,
                fall-off (how fast old peaks sink; log curve, never reaches zero)
 Drag           rotate the view
 Mouse wheel    zoom
 Space          next look (also Winamp's Next / Prev buttons)
 Double-click   fullscreen (Esc to leave)

UNINSTALL
 Delete vis_scope3d.dll and vis_scope3d.ini.

Source: vis_scope3d.c. Rebuild with build.sh (needs gcc-mingw-w64-i686).
