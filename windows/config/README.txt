Graphite Dock Windows configuration templates.

The active user configuration is stored in:
%LOCALAPPDATA%\GraphiteDock\config

To select an included theme, edit theme.txt and put one folder name on its
first line: Default, Matte, Matte-Light, Minimal, Minimal-Light, or Transparent.
The theme can also be changed live from the Settings Center (right-click the dock).

Do not put absolute paths or parent-directory segments in theme.txt.

apps.txt contains one pinned application path per line. Existing entries are retained
when loading the configuration. New items can be pinned from .exe, .lnk, .bat,
and .cmd files using the dock menu or drag-and-drop. Packaged apps can also be
pinned as shell:AppsFolder\<AppUserModelID>.

Running applications that are not pinned appear temporarily and are not written
to apps.txt. Right-click a temporary icon and choose "Закрепить в доке" to keep it.


behavior.txt controls dock positioning and visibility (introduced in 0.10.0).
Use the Settings Center (right-click the dock) to change visibility mode, position,
edge margin, alignment offset, auto-hide delay, animation duration and panel opacity.
Changes are applied without restarting. Manual editing of behavior.txt remains supported.


Select the music player in Settings > Music or right-click an app and choose
"Сделать плеером". The app and optional Windows media source are stored in
music.txt.

behavior.txt also supports panel_opacity=0..100. The default is 0 (fully transparent
dock panel); icon artwork, shadows, indicators and previews are not affected. Set
panel_opacity=100 to restore the selected theme's panel background.
The default show/hide animation is 380 ms and uses a quintic SmootherStep curve.
The Settings Center can adjust the transition duration from 360 to 1500 ms.

The Windows Start button is always inserted as the fixed first dock item. It is a system control and is not stored in apps.txt.


Icon themes (introduced in 0.13.2) are selected from the Settings Center.
WhiteSur is the default rounded, floating icon presentation; System restores
original Windows Shell icons. Icon size and spacing are configurable on the
Appearance page (48 DIP and 12 DIP by default).

Custom raster icon overrides can be placed in:
%LOCALAPPDATA%\GraphiteDock\icon-themes\WhiteSur\icons
Then add mappings to the same folder's mappings.txt, for example:
exe:firefox.exe=icons/firefox.png
exe:telegram.exe=icons/telegram.png
exe:steam.exe=icons/steam.png

PNG, ICO, BMP, JPEG and Direct2D-compatible SVG assets are accepted.
