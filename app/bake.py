#!/usr/bin/env python3
"""Packs the pictures the app draws with into assets.bin. Needs Pillow."""
import math, pathlib, random, struct
from PIL import Image, ImageChops, ImageDraw, ImageEnhance, ImageFilter

HERE = pathlib.Path(__file__).resolve().parent
ART = HERE / "art"
K = 1.16                      # how much bigger than the road on the old screens
SKY_W, SKY_H = 1600, 58
out = []


def add(name, im):
    im = im.convert("RGBA")
    out.append(struct.pack("<16sii", name.encode(), *im.size) + im.tobytes("raw", "BGRA"))


def soften(im):
    """Takes the hard rim off a cut-out."""
    im = im.copy(); w, h = im.size; px = im.load()
    edge = lambda n, i: min(1, max(0, min(i + .5, n - i - .5) / (.12 * n)))
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if 0 < a <= 235:
                k = min(edge(h, y), edge(w, x))
                px[x, y] = (r, g, b, int(max(0, a / 255 * 1.1 - .1) * k * k * (3 - 2 * k) * 255))
    return im


def sky_day():
    full = Image.open(ART / "sky.webp").convert("RGB")
    h = round(full.height * SKY_W / full.width)
    s = full.resize((SKY_W, h), Image.LANCZOS).crop((0, h - SKY_H, SKY_W, h))
    tint = Image.new("RGB", s.size)
    d = ImageDraw.Draw(tint)
    for y in range(SKY_H):
        k = y / (SKY_H - 1)
        d.line((0, y, SKY_W, y), fill=(int(66 + 140 * k), int(132 + 94 * k), int(206 + 34 * k)))
    return Image.blend(ImageEnhance.Brightness(s).enhance(1.35), tint, .55)


def sky_night():
    r = random.Random(7); s = Image.new("RGB", (SKY_W * 2, SKY_H * 2)); d = ImageDraw.Draw(s)
    for y in range(SKY_H * 2):
        k = (y / (SKY_H * 2)) ** 1.6
        d.line((0, y, SKY_W * 2, y), fill=(int(3 + 11 * k), int(5 + 55 * k), int(17 + 65 * k)))
    for _ in range(320):
        x, y, v, q = r.random() * SKY_W * 2, r.random() ** 1.4 * SKY_H * 1.5, r.randint(90, 230), r.choice((.5, .7, 1.1))
        d.ellipse((x - q, y - q, x + q, y + q), fill=(v, v, min(255, v + 15)))
    x = -20
    while x < SKY_W * 2:
        h, w = r.uniform(.35, 1) * 26, r.uniform(14, 26)
        d.polygon([(x, SKY_H * 2), (x + w / 2, SKY_H * 2 - h), (x + w, SKY_H * 2)], fill=(4, 10, 15)); x += w * .45
    return s.resize((SKY_W, SKY_H), Image.LANCZOS)


def backing(lights=True):
    """The back of the truck from above, for reversing: 62 pixels a metre, the bumper at row 136, with its shadow and, in reverse, its lights."""
    w, h, s = 240, 190, 4
    truck = Image.open(ART / "top.png").convert("RGBA")  # 238 pixels a metre, its middle at column 256, the bumper at row 1200
    f = 62 * s / 238
    truck = truck.resize((round(truck.width * f), round(truck.height * f)), Image.LANCZOS)
    im = Image.new("RGBA", (w * s, h * s))
    dark = im.copy(); ImageDraw.Draw(dark).rounded_rectangle(((w / 2 - 58) * s, -60 * s, (w / 2 + 64) * s, 146 * s), 14 * s, fill=(0, 0, 0, 200))
    lamps = Image.new("RGBA", im.size, (255, 255, 255, 0)); d = ImageDraw.Draw(lamps)
    for x in (-46, 46):
        d.ellipse(((w / 2 + x - 17) * s, 122 * s, (w / 2 + x + 17) * s, 160 * s), fill=(255, 255, 255, 120))
    im.alpha_composite(dark.filter(ImageFilter.GaussianBlur(10 * s)))
    if lights: im.alpha_composite(lamps.filter(ImageFilter.GaussianBlur(8 * s)))
    over = Image.new("RGBA", im.size); over.paste(truck, (round(w / 2 * s - 256 * f), round(136 * s - 1200 * f)))
    im.alpha_composite(over)
    return im.resize((w, h), Image.LANCZOS)


def garage(lit=True):
    """The parked picture: the truck at home, with the lamp on or off. Drawn twice as big and shrunk."""
    S, w, h = 2, 586, 320
    im = Image.new("RGB", (w * S, h * S)); d = ImageDraw.Draw(im)
    for y in range(h * S):
        k = y / (226 * S)
        q = (y / S - 226) / 94
        d.line((0, y, w * S, y), fill=(int(44 + 34 * k), int(33 + 24 * k), int(24 + 15 * k)) if y < 226 * S else (int(50 - 22 * q), int(46 - 20 * q), int(44 - 18 * q)))
    for x in range(0, w, 34):
        d.line((x * S, 0, x * S, 226 * S), fill=(38, 28, 20), width=2 * S)
    im.paste(Image.open(ART / "night.png").convert("RGB").crop((150, 10, 400, 150)).resize((132 * S, 74 * S), Image.LANCZOS), (30 * S, 26 * S))
    d.rectangle((26 * S, 22 * S, 166 * S, 104 * S), outline=(24, 17, 12), width=5 * S)
    d.line((96 * S, 24 * S, 96 * S, 102 * S), fill=(24, 17, 12), width=4 * S)

    def light(im, draw, blur, colour, k):
        if not lit:
            return im
        m = Image.new("L", im.size); draw(ImageDraw.Draw(m)); m = m.filter(ImageFilter.GaussianBlur(blur * S))
        return ImageChops.screen(im, Image.merge("RGB", [m.point(lambda v, c=c: min(255, int(v * c / 255 * k))) for c in colour]))
    im = light(im, lambda g: g.polygon([(388 * S, 44 * S), (424 * S, 44 * S), (596 * S, 300 * S), (186 * S, 300 * S)], fill=95), 26, (255, 196, 120), 1)
    d = ImageDraw.Draw(im)
    d.line((406 * S, 0, 406 * S, 30 * S), fill=(16, 12, 9), width=3 * S)
    d.polygon([(396 * S, 28 * S), (416 * S, 28 * S), (434 * S, 46 * S), (378 * S, 46 * S)], fill=(20, 60, 40))
    im = light(im, lambda g: g.ellipse((390 * S, 40 * S, 422 * S, 56 * S), fill=255), 7, (255, 220, 160), 2).convert("RGBA")

    def warm(p, colour):
        a = p.getchannel("A"); q = ImageChops.multiply(p.convert("RGB"), Image.new("RGB", p.size, colour)); q.putalpha(a); return q
    truck = soften(Image.open(ART / "side.png").convert("RGBA"))
    truck = truck.resize((520 * S, truck.height * 520 * S // truck.width), Image.LANCZOS)
    tx, ty = 20 * S, 290 * S - truck.height
    # The cats sit in the bed: in front of its far wall, behind the near rail and the tailgate. This is the opening
    # between those, in pixels of side.png.
    f = 520 * S / 1082
    opening = [(692.5, 100), (694, 110), (696, 121), (700, 127), (707, 131), (713, 133.5), (972, 134), (951, 120.5), (944, 112)]
    near = Image.new("L", truck.size, 255)
    ImageDraw.Draw(near).polygon([(x * f, y * f) for x, y in opening], fill=0)
    truck = warm(truck, (236, 214, 190))
    front = truck.copy(); front.putalpha(ImageChops.multiply(truck.getchannel("A"), near.filter(ImageFilter.GaussianBlur(.5))))
    im.alpha_composite(truck, (tx, ty))
    if not lit:  # only the stars through the window
        window = im.crop((23 * S, 19 * S, 169 * S, 107 * S))
        im = warm(im, (62, 70, 92)); im.paste(window, (23 * S, 19 * S))
        return im.resize((w, h), Image.LANCZOS)
    # The cats come up from behind the near side while the app runs (views.cpp), so they and it are pictures of their own.
    cats = Image.open(ART / "cats.png").convert("RGBA")  # drawn by their own people
    second = Image.new("L", cats.size)  # around the white one: its head, tail and body
    ImageDraw.Draw(second).polygon([(x * .8051 - 324.1, y * .8051 - 223.8) for x, y in ((1200, 370), (1100, 405), (1075, 470), (1058, 505), (1046, 545), (1052, 600),
        (1062, 630), (1000, 622), (965, 640), (968, 690), (1000, 740), (1060, 810), (1090, 850), (1110, 960), (1130, 1000), (1560, 1000), (1560, 370))], fill=255)
    cx, cy = 364 * S, int(ty + 133 * f) - 44 * S
    for name, mask in (("cat_black", ImageChops.invert(second)), ("cat_white", second)):
        c = cats.copy(); c.putalpha(ImageChops.multiply(cats.getchannel("A"), mask))
        c = warm(c.resize((98 * S, c.height * 98 * S // c.width), Image.LANCZOS).crop((0, 0, 98 * S, 52 * S)), (255, 240, 220))
        add(name, c.resize((98, 52), Image.LANCZOS))
        b = cats.copy(); b.putalpha(ImageChops.multiply(cats.getchannel("A"), mask))  # and larger, for on top of the clock (simple.cpp)
        add(name + "_big", warm(b.resize((186, b.height * 186 // b.width), Image.LANCZOS).crop((0, 0, 186, 99)), (255, 240, 220)))
    side = Image.new("RGBA", im.size); side.alpha_composite(front, (tx, ty))
    add("bed_side", side.crop((cx, cy, cx + 176 * S, cy + 90 * S)).resize((176, 90), Image.LANCZOS))
    assert (cx, cy) == (364 * S, 124 * S)  # views.cpp puts them there
    return im.resize((w, h), Image.LANCZOS)


def waking():
    """The startup scene, twice: with every light off, and with them on. The neon sign is a picture of its own."""
    w, h, up, at = 1480, 320, 72, 640
    night = Image.open(ART / "night.png").convert("RGB")
    im = Image.new("RGB", (w, h)); px = im.load()
    r = random.Random(11)
    mix = lambda p, q, k: tuple(int(i + (j - i) * k) for i, j in zip(p, q))
    for y in range(h):
        for x in range(w):
            if y < 105:  # night, with a last bit of light low behind the truck
                glow = max(0, 1 - ((x - at - 330) / 620) ** 2) ** 2 * (y / 105) ** 1.7
                px[x, y] = mix(mix((3, 5, 14), (9, 26, 44), (y / 105) ** 1.4), (30, 128, 132), glow * .85)
            else:
                k = min(1, (y - 105) / 120)
                px[x, y] = mix((11, 17, 27), (4, 6, 9), k * k * (3 - 2 * k))
    d = ImageDraw.Draw(im)
    for _ in range(230):
        x, y, v, q = r.random() * w, r.random() ** 1.4 * 84, r.randint(80, 220), r.choice((.5, .7, 1))
        d.ellipse((x - q, y - q, x + q, y + q), fill=(v, v, min(255, v + 12)))
    x = -10
    while x < w:
        t, b = r.uniform(.4, 1) * 20, r.uniform(8, 15)
        d.polygon([(x, 106), (x + b / 2, 106 - t), (x + b, 106)], fill=(3, 9, 14)); x += b * .5
    # the truck, with its sides melted into the dark around it
    crop = night.crop((0, up, 480, up + h))
    mask = Image.new("L", crop.size, 255); m = mask.load()
    for x in range(480):
        k = min(1, x / 40, (479 - x) / 90 if x > 389 else 1)
        for y in range(h):  # only the truck and the ground: the sky is the wide one
            q = k * min(1, max(0, (y - 101) / 5)) * min(1, (h - y) / 70)
            m[x, y] = int(255 * q * q * (3 - 2 * q))
    im.paste(crop, (at, 0), mask)
    # its headlights reach on over the ground
    beam = Image.new("L", (w, h)); b = beam.load()
    for x in range(at + 392, w):
        f = (x - at - 392) / (w - at - 392)
        for y in range(108, h):
            v = (y - 170 - 26 * f) / ((52 if y < 170 + 26 * f else 66) + 40 * f)
            if abs(v) < 1:
                k = min(1, (x - at - 392) / 88)
                b[x, y] = int(225 * (1 - v * v) ** 1.6 * (1 - f) ** 1.7 * k * k * (3 - 2 * k))
    beam = beam.filter(ImageFilter.GaussianBlur(9))
    lit = ImageChops.screen(im, Image.merge("RGB", [beam.point(lambda v, c=c: v * c // 255) for c in (255, 246, 222)]))
    off = ImageEnhance.Color(ImageEnhance.Brightness(im).enhance(.13)).enhance(.35)
    # with the lights off nothing shines on the ground either
    off.paste(im.crop((0, 0, w, 105)), (0, 0))  # the sky is there from the start
    return off, lit


def whole_shadow(im):  # the truck's shadow stops short at the picture's sides: there it fades away instead
    near = Image.new("L", im.size, 0)
    ImageDraw.Draw(near).rectangle((22, 22, im.width - 23, im.height - 23), fill=255)
    near = near.filter(ImageFilter.GaussianBlur(9))
    r, g, b, a = im.split()
    body = ImageChops.lighter(ImageChops.lighter(r, g), b).point(lambda v: min(255, max(0, v - 8) * 12))
    im.putalpha(ImageChops.multiply(a, ImageChops.lighter(near, body)))
    return im


for name, size in (("grass", 1024), ("asphalt", 512), ("gravel", 256)):
    add(name, Image.open(ART / f"ground_{name}.webp").convert("RGB").resize((size, size), Image.LANCZOS))
add("sky_day", sky_day())
add("sky_night", sky_night())
for i, name in enumerate(("tree_a", "tree_b", "pine", "bush_a")):
    add(f"plant{i}", Image.open(ART / f"plant_{name}.webp").convert("RGBA").resize((256, 256), Image.LANCZOS))
t = soften(Image.open(ART / "tina.png").convert("RGBA"))
add("tina", t.resize((round(200 * K), round(t.height * 200 * K / t.width)), Image.LANCZOS))
add("lead", soften(Image.open(ART / "lead.png").convert("RGBA")))
# the same sign as in the truck's mirrors; the comma has only the left one
blind = Image.open(ART / "blind_spot_left.png").convert("RGBA")
add("blind_left", blind)
add("blind_right", blind.transpose(Image.FLIP_LEFT_RIGHT))
add("garage", garage())
add("garage_dark", garage(False))
add("top", backing())
add("top_going", backing(False))
above, beside = whole_shadow(Image.open(ART / "top.png").convert("RGBA")), Image.open(ART / "side.png").convert("RGBA")
add("truck_above", above.rotate(-90, expand=True).resize((500, 224), Image.LANCZOS))  # its nose to the right
add("truck_small", above.resize((104, 232), Image.LANCZOS))
add("truck_beside", beside.resize((560, 200), Image.LANCZOS))
dark, lit = waking()
add("wake_dark", dark)
add("wake_lit", lit)
sign = Image.open(ART / "night_sign.png").convert("RGBA")
add("wake_sign", sign)
add("bp_logo", Image.open(ART / "bluepilot_logo.png").convert("RGBA"))
# ===== the two on the map: a few flat faces each. x is metres ahead of the nose, y to the right, z up =====
def solid(faces, k, long, wide, w, h, top):
    """k pixels a metre, seen from 47 degrees up; its nose stands on the ground `top` below the upper edge."""
    q, se, ce = 4, math.sin(math.radians(47)), math.cos(math.radians(47))
    im = Image.new("RGBA", (w * 2 * q, h * 2 * q)); d = ImageDraw.Draw(im); f = 2 * q
    for pts, col in faces:
        d.polygon([((w / 2 + y * k) * f, (top - (x * se + z * ce) * k) * f) for x, y, z in pts], fill=col)
    shadow = Image.new("RGBA", (w * 2, h * 2))
    ImageDraw.Draw(shadow).rounded_rectangle([w - wide * k - 4, top * 2 - 4, w + wide * k + 8, (top + long * se * k + 2) * 2], 14, fill=(0, 0, 0, 185))
    shadow = shadow.filter(ImageFilter.GaussianBlur(6))
    shadow.alpha_composite(im.resize(shadow.size, Image.LANCZOS))
    return shadow


def shade(c, f): return tuple(min(255,int(v*f)) for v in c)
def loft(secs,c,glass=None):   # cross sections from front to back: x, half width, z low, z high, half width on top; tops and sides
    o=[]
    for (x0,w0,l0,h0,t0),(x1,w1,l1,h1,t1) in zip(secs,secs[1:]):
        for s in(-1,1): o.append(([(x0,s*w0,l0),(x1,s*w1,l1),(x1,s*t1,h1),(x0,s*t0,h0)],shade(c,.62)))
        slope=(h1-h0)/max(.01,x0-x1); o.append(([(x0,-t0,h0),(x0,t0,h0),(x1,t1,h1),(x1,-t1,h1)],shade(c,1.08 if slope>-.1 else .85)))
    x,w,l,h,t=secs[-1]; o.append(([(x,-w,l),(x,w,l),(x,t,h),(x,-t,h)],shade(c,.72))); return o
PAINT, GLASS, BED = (66, 158, 52), (28, 38, 52), (26, 29, 33)
def map_truck():
    f=[]
    for x in(-.95,-4.0):
        for s in(-1,1): f.append(([(x+.38,s*.98,0),(x-.38,s*.98,0),(x-.38,s*.98,.72),(x+.38,s*.98,.72)],(14,16,19)))
    f+=loft([(0,.78,.3,.78,.7),(-.35,.93,.3,.98,.84),(-1.5,.95,.3,1.08,.88),(-5.05,.95,.3,1.08,.92)],PAINT)
    f.append(([(-.3,-.42,.99),(-.3,.42,.99),(-1.45,.5,1.09),(-1.45,-.5,1.09)],shade(PAINT,1.2)))             # hood
    f.append(([(-3.55,-.76,1.09),(-3.55,.76,1.09),(-4.93,.76,1.09),(-4.93,-.76,1.09)],BED))                # bed
    for i in range(5): y=-.6+i*.3; f.append(([(-3.7,y-.03,1.09),(-3.7,y+.03,1.09),(-4.85,y+.03,1.09),(-4.85,y-.03,1.09)],(52,57,63)))
    f+=loft([(-1.45,.86,1.07,1.09,.84),(-2.05,.86,1.07,1.72,.68),(-3.2,.86,1.07,1.72,.68),(-3.5,.86,1.07,1.12,.84)],PAINT)
    f.append(([(-1.52,-.79,1.14),(-1.52,.79,1.14),(-1.98,.67,1.64),(-1.98,-.67,1.64)],(70,96,120)))        # windshield
    f.append(([(-3.23,-.64,1.66),(-3.23,.64,1.66),(-3.47,.76,1.18),(-3.47,-.76,1.18)],GLASS))                 # back window
    f.append(([(-2.1,-.6,1.73),(-2.1,.6,1.73),(-3.12,.6,1.73),(-3.12,-.6,1.73)],shade(PAINT,1.22)))               # roof
    for s in(-1,1): f.append(([(-1.75,s*.92,1.0),(-1.75,s*1.16,1.0),(-1.95,s*1.16,1.18),(-1.95,s*.92,1.18)],(20,24,28)))
    x=-5.06
    f.append(([(x,-.93,.3),(x,.93,.3),(x,.93,.48),(x,-.93,.48)],(24,27,31)))
    for s in(-1,1): f.append(([(x,s*.93,.6),(x,s*.72,.6),(x,s*.72,1.04),(x,s*.93,1.04)],(255,62,54)))
    f.append(([(x,-.2,.68),(x,.2,.68),(x,.2,.86),(x,-.2,.86)],(235,238,240)))
    return f
def map_car(c=(222,228,235)):
    f=[]
    for x in(-.9,-3.7):
        for s in(-1,1): f.append(([(x+.33,s*.93,0),(x-.33,s*.93,0),(x-.33,s*.93,.62),(x+.33,s*.93,.62)],(14,16,19)))
    f+=loft([(0,.72,.25,.62,.66),(-.4,.88,.25,.78,.8),(-1.4,.9,.25,.9,.84),(-4.6,.9,.25,.95,.84)],c)
    f+=loft([(-1.3,.82,.88,.9,.8),(-2.1,.82,.88,1.42,.62),(-3.2,.82,.88,1.42,.62),(-4.0,.82,.88,.97,.78)],c)
    f.append(([(-1.4,-.74,.96),(-1.4,.74,.96),(-2.05,.6,1.38),(-2.05,-.6,1.38)],(70,96,120))); f.append(([(-3.27,-.58,1.38),(-3.27,.58,1.38),(-3.93,.72,1.01),(-3.93,-.72,1.01)],GLASS))
    x=-4.61
    for s in(-1,1): f.append(([(x,s*.88,.6),(x,s*.5,.6),(x,s*.5,.86),(x,s*.88,.86)],(255,62,54)))
    f.append(([(x,-.88,.25),(x,.88,.25),(x,.88,.4),(x,-.88,.4)],(60,66,74)))
    return f


add("map_truck", solid(map_truck(), 18.5, 5.05, 1.9, 66, 94, 14))
add("map_car", solid(map_car(), 12, 4.6, 1.8, 46, 60, 10))
data = struct.pack("<4si", b"TINA", len(out)) + b"".join(out)
(HERE / "assets.bin").write_bytes(data)
print(f"assets.bin: {len(out)} pictures, {len(data) / 1e6:.1f} MB")
