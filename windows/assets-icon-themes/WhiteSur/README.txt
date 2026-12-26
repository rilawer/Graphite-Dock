Graphite Dock WhiteSur-inspired icon style

Default presentation is the 0.13.2 rounded tile style: app-aware accent background,
soft tile shadow, subtle gloss and icon inset. This is a dock rendering style,
not a copy of the complete upstream WhiteSur icon artwork.

Optional external icon artwork can be imported into:
%LOCALAPPDATA%\GraphiteDock\icon-themes\WhiteSur

The Windows loader supports PNG, ICO, BMP, JPG and JPEG. Use mappings.txt to map
Windows process names or AppUserModelIDs to image files, for example:
exe:firefox.exe=icons/firefox.png
exe:telegram.exe=icons/telegram.png
appid:vendor.application=icons/application.png

Icon themes using index.theme, inheritance and SVG are not automatically
installed or fully parsed by the current Windows loader. Convert SVG to PNG and
add an explicit mapping where needed.

Optional importer: windows\IMPORT-WHITESUR.cmd
See upstream license and README files in the imported theme folder.
