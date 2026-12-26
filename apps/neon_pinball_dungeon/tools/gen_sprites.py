"""Small hard-edged cabinet tiles. Coordinates here are native 240x427 pixels."""
from PIL import Image, ImageDraw, ImageOps

INK = "#0c0a12"
D = "#241c26"
I = "#444052"
S = "#858692"
H = "#d0d2c6"
BR = "#713525"
B = "#b86a32"
G = "#ffbc60"
W = "#fff7ce"
R = "#c72e15"
F = "#ff7615"
ICE = "#7fc1ef"
RAMPS = [
    ("#531720", "#a72510", "#ec5011", "#ffac21", "#ffe672"),
    ("#111d48", "#1f4783", "#327dca", "#78d0ff", "#d7ffff"),
    ("#390c20", "#7b1020", "#c61324", "#fe4533", "#ff9765"),
]


def bosses(path):
    for i, (name, w, h, y) in enumerate([("forge", 122, 62, 35), ("abyssal", 128, 59, 29),
                                          ("overlord", 128, 59, 38)]):
        im = Image.open(path / f"boss_stage{i+1}_{name}.png")
        assert im.mode == "RGBA" and im.size == (w, h)
        yield im, y


def tile(w, h):
    return Image.new("RGBA", (w, h))


def dome(stage):
    # 18 logical pixels across the working rubber, recessed metal skirt.
    im = tile(18, 18)
    d = ImageDraw.Draw(im)
    ramp = RAMPS[stage]
    for box, c in [((0,0,17,17),INK), ((1,2,16,16),I), ((1,3,16,15),D),
                   ((0,0,17,14),BR), ((1,0,16,13),G), ((1,1,16,13),B),
                   ((2,1,15,13),INK), ((3,2,14,12),ramp[0]),
                   ((3,2,14,11),ramp[1]), ((4,2,13,10),ramp[2]),
                   ((5,2,12,8),ramp[3]), ((6,2,11,6),ramp[4])]:
        d.ellipse(box,c)
    for x,y in [(1,6),(15,6),(4,1),(12,1),(4,12),(12,12)]:
        d.rectangle((x,y,x+1,y+1),D)
        d.point((x,y),H)
    d.line([(5,6),(6,4),(9,3)],W)
    d.line([(6,9),(9,10),(11,9)],ramp[4])
    d.rectangle((8,5,10,7),ramp[2])
    d.point((9,5),W)
    for x,y in [(3,13),(6,15),(10,15),(13,13)]:
        d.line((x,y,x+1,y),ramp[3])
    return im


# Half masks are mirrored at the centre. Upper-left bevels and seams are
# hand placed so even the smallest drone remains legible on moving ice.
PALETTE = dict(zip("XdsihbgoaFrwlc", [INK,D,I,S,H,BR,B,G,"#ffcf84",F,R,W,"#28508c",ICE]))
MASKS = {
    "DRONE": [
        "       XX", " X   XXih", "XhXXXiggg", "XsiXsgbbd", "XsdXbbXXX",
        "XhiXdXrFw", " XsXdgXXX", " XbXiihsi", "  XXdssdX", " XgXdXXri",
        " XbXX XFo", "  XX   Xr", "        F"],
    "TURRET": [
        "     XXXXhh", "    Xhgggii", "   XgbbdXss", " XXgbXhdXbd", "XhiXbXsXbga",
        "XssXXXibgbd", "XdhiiXgbrXX", "XdsdsXbbXFw", " XssXXddXrF", " XgXhsgbXXX",
        " XbXisdbgsd", "XiiXdddbXhh", "XsdXssXXisd", "XdiXdbggXii", "XgsXidbbXdd",
        "XbdXXsddXii", "XdsXgXXXbgg", "XiiXbbbXdbd", "XddXddXXddd", " XXX    XXX"],
    "BARREL": [
        "  XXXXXXX", " Xahhiggg", " Xgdssbbb", " XbXXrrrr", "Xhihigggo", "XsdbXXXrr",
        "XrXFrogXw", "XFXoFXXow", "XFXaXoowa", "XrXFaXXoF", "XbXoragXF", "XsXbXrrrr",
        "Xihhigggo", "Xsdssdbbb", " Xdbgogbb", " Xsdddbbb", "  XXXXXXX"],
    "WALKER": [
        "  X    XXX", " XhX XXgig", " XisXhggbb", "XhgXsgbdss", "XgbXibbXXX",
        "XsdXsdXrFo", "XigXXsgXXX", "XsdXgbbihs", "XsXXsddsss", " XhXsbgbdr",
        " XiXdsbXow", " XsXXddXFo", "XhhigXXgbr", "XissdXdbgg", "XsdXXiiXdd",
        " XXgXsdXss", " XgbXiiXXX", " XsXXdsX  ", "XhiiggbX  ", "XssdddsX  ", " XXXXXXX  "],
    "ELITE": [
        "  X        X", " XhX    XXXh", " XchX XXicli", " XlcXXhcllsd", " XXlhXlcXhdX",
        " XgXlXsiXcbX", "XhggXidXXsbX", "XislcXhbXdcw", "XslXcXsbgXXX", "XdlXiXdXsgbi",
        "XcXXsXgXddlX", "XhXilXbXscXw", "XcXssXXicXwh", "XlXdhisXslXc", " XiXdsXggdlX",
        " XsXihXbgisb", " XdXssXdbggg", "  XXXdXisdbb", "   XiiXdsXXX", "  XhcgXiiX  ",
        "  XssbXssX  ", "   XXXXXX   "],
    "REPAIR": [
        "   X  XX", " XXiXXih", "XhiXgbgg", "XsdXbXXr", "XdiXXrXw", " XgXrwww",
        " XbXrrXw", "XgsXirXr", "XsXdsXXb", "XbXXsgbb", " XX XddX", "     XFX", "      o "],
}


def mask(lines):
    w = len(lines[0])
    im = tile(2*w-1, len(lines))
    for y, row in enumerate(lines):
        assert len(row) == w, row
        for x, key in enumerate(row):
            if key != " ":
                col = PALETTE[key]
                im.paste(col, (x, y, x+1, y+1))
                im.paste(col, (2*w-x-2, y, 2*w-x-1, y+1))
    return im


def balls():
    # Normal and power skins share the 9px chrome silhouette. The two
    # smaller Titan levels round to 10px, the final upgrade to 11px.
    for i, edge in enumerate([H,F,ICE,G,W,G]):
        n = 11 if i == 3 else 10 if i == 5 else 9
        m = n//2
        im = tile(n,n)
        d = ImageDraw.Draw(im)
        d.ellipse((0,0,n-1,n-1),INK)
        d.ellipse((1,1,n-2,n-2),edge)
        d.ellipse((2,2,n-3,n-3),"#3e5265")
        d.ellipse((1,1,n-3,m+1),"#bcd8e0")
        d.polygon([(1,m),(m,m+1),(n-3,m-1),(n-2,m-1),(n-3,m+1),(m,n-2),(2,m+2)],"#213049")
        d.line([(m-1,n-2),(m+1,n-2),(n-3,m+1)],edge)
        d.rectangle((2,2,m-1,m-1),"#ffffff")
        d.point((m,1),W)
        d.point((n-3,m+1),"#ffffff")
        if i in (3,5):
            for x,y in [(1,m),(m,1),(n-3,m),(m,n-3)]:
                d.rectangle((x,y,x+1,y+1),BR)
                d.point((x,y),W)
        if i == 2:
            d.line([(6,2),(4,5),(5,5),(3,7)],W)
        if i in (1,4):
            d.line([(2,5),(4,6),(7,4)],R if i == 1 else G)
        yield im


def sling(stage):
    im = tile(40, 49)
    d = ImageDraw.Draw(im)
    d.polygon([(0,1),(6,23),(37,48),(39,44),(4,0)], INK)
    d.polygon([(2,3),(8,22),(36,44)], S)
    d.polygon([(4,6),(9,22),(33,41)], D)
    for i in range(5):
        x, y = 9+4*i, 17+4*i
        d.polygon([(x,y),(x+2,y+2),(x+1,y+6),(x-1,y+4)], B)
    d.line((2,2,37,45), BR, 4)
    d.line((3,1,38,44), RAMPS[stage][3], 2)
    d.line((4,1,39,44), RAMPS[stage][4])
    for x, y in [(3,3),(9,21),(35,42)]:
        d.ellipse((x-2,y-2,x+2,y+2), INK)
        d.rectangle((x-1,y-1,x+1,y+1), I)
        d.line((x-1,y-1,x,y-1), H)
    return im


def relic(i):
    im = tile(32, 32)
    d = ImageDraw.Draw(im)
    if i == 0:
        for c, pts in [(R,[(4,19),(9,9),(10,15),(17,1),(21,13),(25,9),(28,21),(22,28),(12,30),(6,26)]),
                       (F,[(8,22),(12,15),(15,18),(19,8),(24,21),(19,28),(13,28)]),
                       (W,[(12,24),(17,16),(20,25),(17,28),(14,28)])]:
            d.polygon(pts,c)
    if i == 1:
        d.polygon([(16,2),(26,2),(19,12),(26,12),(9,31),(14,18),(6,18)], ICE)
        d.polygon([(18,3),(23,3),(15,14),(21,14),(13,24),(17,16),(10,16)], W)
        for x,y in [(5,9),(25,23)]:
            d.line((x-2,y,x+2,y), ICE)
            d.line((x,y-2,x,y+2), W)
    if i == 2:
        for x,y in [(8,19),(24,19),(16,9)]:
            d.polygon([(x,y-8),(x+6,y),(x,y+9),(x-6,y)], "#28508c", ICE)
            d.polygon([(x,y-6),(x,y),(x-5,y)], W)
            d.polygon([(x,y+7),(x,y),(x+4,y)], ICE)
    if i == 3:
        d.polygon([(3,11),(9,4),(23,4),(29,11),(26,26),(17,30),(17,18),(25,14),(16,15),(7,14),(15,18),(15,30),(6,26)], S,G)
        d.polygon([(16,1),(19,7),(16,18),(13,7)], G,W)
        d.rectangle((6,19,8,24), I)
        d.rectangle((24,19,26,24), I)
    if i == 4:
        d.polygon([(3,6),(16,2),(29,6),(27,19),(16,30),(5,19)], I,G,2)
        d.polygon([(16,5),(26,8),(24,18),(16,26)], ICE)
        d.polygon([(16,6),(20,15),(16,23),(12,15)], W)
    if i == 5:
        d.ellipse((4,4,28,28), outline=R,width=3)
        for a,b in [(0,10),(22,31)]:
            d.line((a,16,b,16),G,2)
            d.line((16,a,16,b),G,2)
        d.polygon([(16,9),(21,16),(16,23),(11,16)],W,F)
    if i == 6:
        d.arc((4,4,28,28),0,180,R,7)
        for x in (4,22):
            d.rectangle((x,4,x+6,16),R)
            d.rectangle((x,4,x+6,9),H)
            d.line((x,4,x+6,4),W)
        d.line([(16,2),(13,10),(18,10),(15,17)],G,2)
    if i == 7:
        for x in (6,20):
            d.rectangle((x,3,x+6,25),I,G)
            d.line((x+2,4,x+2,24),H)
            for y in (7,12,17):
                d.rectangle((x-1,y,x+7,y+2), B)
        d.rectangle((4,22,28,28),S,BR)
        d.polygon([(16,17),(21,25),(16,31),(11,25)],F,W)
    return im


def parts():
    out = {name: mask(lines) for name, lines in MASKS.items()}
    # The reflected horizon and glint are deliberately asymmetric.
    out["LIFE"] = life = tile(9, 9)
    d = ImageDraw.Draw(life)
    d.ellipse((0,0,8,8), INK)
    d.ellipse((1,1,7,7), S)
    d.ellipse((1,1,6,5), "#c4d9dc")
    d.polygon([(1,5),(3,6),(6,4),(7,3),(7,5),(4,7),(2,6)], "#213049")
    d.line([(4,7),(6,6),(7,5)], H)
    d.rectangle((2,2,3,3), "#ffffff")
    d.point((4,1), "#ffffff")
    for i in range(3):
        out[f"CAP{i}"] = dome(i)
        out[f"SLING_L{i}"] = sling(i)
        out[f"SLING_R{i}"] = ImageOps.mirror(sling(i))
    for i in range(8):
        out[f"MOD{i}"] = relic(i)
    return out
