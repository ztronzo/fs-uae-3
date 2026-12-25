Summary: Menu and Chat Font
Type: String
Default:
Example: topaz-outline
Since: 3.3.0

The font for the menu (F12), the messages on the screen and the chat in net
play. Included fonts:

* topaz (the font of the Amiga)
* topaz-outline
* fixedsys
* fixedsys-outline

The ones with an outline are easier to read on top of a bright picture.

This can also be the path to a PNG image with a font in the same layout as
share/fs-uae/menu_font.png: RGBA, with the first 256 Unicode characters. Every
row of characters starts with a line of pixels which has one color where there
are characters, and another color (that of the first pixel of the image)
between them.

If the font cannot be loaded, the default font is used.
