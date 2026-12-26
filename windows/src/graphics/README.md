# Direct2D graphics layer

`D2DRenderer` owns the Direct2D factory, WIC imaging factory, DC render target, and cached Direct2D icon bitmaps.

The main window remains responsible for Win32 input, item lifecycle, process tracking, and the layered-window surface. It supplies a lightweight `DockRenderItem` list to the renderer. The renderer draws the dock surface into a premultiplied-alpha 32-bit DIB-backed DC; the caller then composites it with `UpdateLayeredWindow`.

Shell icon handles (`HICON` and `HBITMAP`) remain owned by the application. The renderer caches only its converted `ID2D1Bitmap` representations and releases them before the source handles are destroyed.
