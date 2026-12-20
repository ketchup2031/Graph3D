"""Generate Graph3D Technical Italic from the OpenGost Type B TT v0.3 font."""
import argparse
import math

from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", help="OpenGostTypeB-Regular.ttf, version 0.3")
    parser.add_argument("destination", help="Graph3DTechnical-Italic.ttf")
    args = parser.parse_args()
    with TTFont(args.source, recalcTimestamp=False) as font:
        if font["name"].getBestFamilyName() != "OpenGost Type B TT" or font["head"].unitsPerEm != 1700:
            parser.error("Expected OpenGost Type B TT v0.3")
        # A slope of 75 degrees above the horizontal is 15 degrees from the vertical.
        shear = math.tan(math.radians(15))
        outlines = font.getGlyphSet()
        glyphs = {}
        for name in font.getGlyphOrder():
            pen = TTGlyphPen(outlines)
            outlines[name].draw(TransformPen(pen, (1, 0, shear, 1, 0, 0)))
            glyphs[name] = pen.glyph()
        for name, glyph in glyphs.items():
            font["glyf"][name] = glyph
        # The upright font's hinting and positioning are not valid for the slanted outlines.
        for table in ("cvt ", "fpgm", "prep", "kern", "GPOS", "FFTM", "PfEd"):
            if table in font:
                del font[table]
        for name, glyph in glyphs.items():
            glyph.recalcBounds(font["glyf"])
            width, _ = font["hmtx"][name]
            font["hmtx"][name] = (width, getattr(glyph, "xMin", 0))
        font["post"].italicAngle = -15
        font["head"].macStyle |= 0x02
        font["OS/2"].fsSelection = (font["OS/2"].fsSelection & ~0x40) | 0x01
        names = font["name"]
        renamed = {
            1: "Graph3D Technical",
            2: "Italic",
            3: "Graph3D Technical Italic 1.0",
            4: "Graph3D Technical Italic",
            5: "Version 1.0",
            6: "Graph3DTechnical-Italic",
            16: "Graph3D Technical",
            17: "Italic",
        }
        records = [(rec.nameID, rec.platformID, rec.platEncID, rec.langID) for rec in names.names]
        for name_id, platform, encoding, language in records:
            if name_id in renamed:
                names.setName(renamed[name_id], name_id, platform, encoding, language)
        for name_id, value in renamed.items():
            names.setName(value, name_id, 3, 1, 0x409)
        names.setName("75-degree adaptation of OpenGost Type B TT for Graph3D.", 10, 3, 1, 0x409)
        font.save(args.destination)


if __name__ == "__main__":
    main()
