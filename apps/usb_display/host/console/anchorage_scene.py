"""Anchorage Naval Bridge scene for THE HUB V3 PC Console.

100% original procedural vector + raster UI fusing a naval tactical bridge
with a KanColle-inspired home-port (母港) compass-rosette command cluster and
top resource-style telemetry bar.

Design space: 1280 x 720, uniformly scaled and letterboxed to any window size.
All transport, VDD, USB, and board state remain owned by g32_console.App.
"""
from __future__ import annotations

import math
import time
import tkinter as tk
from PIL import Image, ImageDraw, ImageFilter, ImageTk

# Naval Bridge & Home-Port Palette
NAVY_DEEP   = '#09131c'
NAVY_BG     = '#0e1d2a'
NAVY_PANEL  = '#132636'
NAVY_CARD   = '#183044'
NAVY_HOVER  = '#20405a'
BRASS       = '#e6c373'
BRASS_DIM   = '#9c8248'
BRASS_DARK  = '#544423'
CYAN        = '#5ec7d4'
CYAN_DIM    = '#2c6978'
IVORY       = '#e7eff5'
SLATE_TEXT  = '#8ba6ba'
CORAL       = '#e86f52'
EMERALD     = '#5cd69a'


def polygon_contains(points, x, y):
    inside = False
    for (ax, ay), (bx, by) in zip(points, points[1:] + points[:1]):
        if (ay > y) != (by > y) and x < (bx - ax) * (y - ay) / (by - ay) + ax:
            inside = not inside
    return inside


def circle_poly(cx, cy, r, sides=32, start_deg=0.0):
    pts = []
    for i in range(sides):
        a = math.radians(start_deg + 360.0 * i / sides)
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def chamfer_rect(x0, y0, x1, y1, cut=10):
    c = min(cut, (x1 - x0) * 0.25, (y1 - y0) * 0.25)
    return [
        (x0 + c, y0), (x1 - c, y0), (x1, y0 + c), (x1, y1 - c),
        (x1 - c, y1), (x0 + c, y1), (x0, y1 - c), (x0, y0 + c),
    ]


def hex_petal(cx, cy, rx, ry, rot_deg=0.0):
    """Distinctive naval pennant / hexagonal command petal around the compass."""
    raw = [
        (-rx * 0.86, -ry), (rx * 0.86, -ry),
        (rx, 0.0), (rx * 0.86, ry),
        (-rx * 0.86, ry), (-rx, 0.0),
    ]
    rad = math.radians(rot_deg)
    ca, sa = math.cos(rad), math.sin(rad)
    return [(cx + px * ca - py * sa, cy + px * sa + py * ca) for px, py in raw]


class SceneControl:
    """Interactive control item with unified polygon hit-testing and draw metadata."""

    def __init__(self, scene, key, title, subtitle, icon, points, command,
                 center, kind='deck', radius=0, badge=None):
        self.scene = scene
        self.key = key
        self.title = title
        self.subtitle = subtitle
        self.icon = icon
        self.points = points
        self.command = command
        self.center = center
        self.kind = kind      # 'sortie', 'petal', 'deck', 'top'
        self.radius = radius
        self.badge = badge
        self._sel = False

    def set_selected(self, on):
        if self._sel != bool(on):
            self._sel = bool(on)
            self.scene.schedule()

    def _activate(self):
        self.command()

    def bounds(self):
        xs, ys = zip(*self.points)
        return min(xs), min(ys), max(xs), max(ys)

    def hit(self, x, y):
        if self.kind == 'sortie' and self.radius > 0:
            return math.hypot(x - self.center[0], y - self.center[1]) <= self.radius
        return polygon_contains(self.points, x, y)


class SceneCaption:
    """Presentation adapter matching App's lbl_* .configure(text=...) calls."""

    def __init__(self, scene):
        self.scene = scene
        self.text = ''

    def configure(self, **kw):
        if 'text' in kw:
            self.text = kw['text']
            self.scene.schedule()


def _build_nautical_backdrop(w, h):
    """Render the static deep-sea nautical chart backdrop once per resize."""
    im = Image.new('RGB', (w, h), (10, 20, 30))
    d = ImageDraw.Draw(im)

    # Vertical deep-ocean atmospheric gradient
    for y in range(h):
        t = y / max(1, h - 1)
        r = int(9 + 11 * math.sin(t * math.pi * 0.75) + 4 * (1 - t))
        g = int(20 + 20 * math.sin(t * math.pi * 0.7) + 8 * (1 - t))
        b = int(31 + 26 * math.sin(t * math.pi * 0.65) + 12 * (1 - t))
        d.line([(0, y), (w, y)], fill=(r, g, b))

    # Subtle sunlit-harbor top-left glow + warm brass compass ambience
    glow = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    sx, sy = w / 1280.0, h / 720.0
    gd.ellipse([int(-120 * sx), int(-160 * sy), int(620 * sx), int(460 * sy)],
               fill=(78, 178, 198, 28))
    gd.ellipse([int(110 * sx), int(200 * sy), int(420 * sx), int(520 * sy)],
               fill=(230, 195, 115, 22))
    gd.ellipse([int(440 * sx), int(120 * sy), int(890 * sx), int(570 * sy)],
               fill=(46, 130, 158, 24))
    glow = glow.filter(ImageFilter.GaussianBlur(radius=max(12, int(44 * sx))))
    im = Image.alpha_composite(im.convert('RGBA'), glow).convert('RGB')
    d = ImageDraw.Draw(im)

    # Fine nautical chart coordinate grid
    step_x = max(24, int(64 * sx))
    step_y = max(24, int(64 * sy))
    for x in range(step_x, w, step_x):
        d.line([(x, int(62 * sy)), (x, int(666 * sy))], fill=(20, 42, 58), width=1)
    for y in range(int(64 * sy), int(666 * sy), step_y):
        d.line([(0, y), (w, y)], fill=(20, 42, 58), width=1)

    # Rhumb lines radiating from the central radar anchor (665, 355)
    rcx, rcy = int(665 * sx), int(355 * sy)
    for deg in range(0, 360, 30):
        rad = math.radians(deg)
        d.line([(rcx, rcy), (int(rcx + math.cos(rad) * 520 * sx),
                             int(rcy + math.sin(rad) * 520 * sy))],
               fill=(24, 52, 70), width=1)

    # Bathymetric / tactical range rings around center viewport
    for rr in (105, 168, 232, 296):
        rx, ry = int(rr * sx), int(rr * sy)
        d.ellipse([rcx - rx, rcy - ry, rcx + rx, rcy + ry], outline=(30, 64, 84), width=1)

    # Decorative faint compass rose around the left home-port sortie cluster (258, 368)
    lcx, lcy = int(258 * sx), int(368 * sy)
    for rr in (122, 186, 228):
        rx, ry = int(rr * sx), int(rr * sy)
        d.ellipse([lcx - rx, lcy - ry, lcx + rx, lcy + ry], outline=(42, 62, 70), width=1)
    for deg in range(0, 360, 15):
        rad = math.radians(deg)
        r0 = 114 if deg % 45 == 0 else 118
        r1 = 128 if deg % 45 == 0 else 124
        d.line([(int(lcx + math.cos(rad) * r0 * sx), int(lcy + math.sin(rad) * r0 * sy)),
                (int(lcx + math.cos(rad) * r1 * sx), int(lcy + math.sin(rad) * r1 * sy))],
               fill=(102, 88, 52) if deg % 45 == 0 else (46, 72, 86), width=1)

    # Top Admiral Bar & Bottom Ticker Bar metallic base bands
    d.rectangle([0, 0, w, int(62 * sy)], fill=(11, 23, 34))
    d.line([(0, int(62 * sy)), (w, int(62 * sy))], fill=(94, 78, 44), width=max(1, int(2 * sy)))
    d.rectangle([0, int(666 * sy), w, h], fill=(10, 21, 31))
    d.line([(0, int(666 * sy)), (w, int(666 * sy))], fill=(38, 76, 98), width=1)

    # Right bridge instrument rack subtle backing bay
    rx0, ry0, rx1, ry1 = int(938 * sx), int(84 * sy), int(1254 * sx), int(646 * sy)
    d.polygon([(int(x * sx), int(y * sy)) for x, y in chamfer_rect(938, 84, 1254, 646, 16)],
              fill=(13, 27, 39), outline=(44, 82, 104))
    # Subtle brass corner brackets on the right rack
    for bx, by, dx, dy in ((rx0, ry0, 18, 18), (rx1, ry0, -18, 18),
                           (rx0, ry1, 18, -18), (rx1, ry1, -18, -18)):
        d.line([(bx, by + dy), (bx, by), (bx + dx, by)], fill=(176, 144, 76), width=2)

    return im


class AnchorageScene(tk.Canvas):
    """Naval Bridge & Home-Port interactive canvas for THE HUB V3."""

    DESIGN_W = 1280.0
    DESIGN_H = 720.0

    def __init__(self, parent, app, theme):
        super().__init__(parent, bg=NAVY_DEEP, highlightthickness=0, bd=0, takefocus=True)
        self.app = app
        self.th = theme
        self.controls: list[SceneControl] = []
        self.hover: SceneControl | None = None
        self.focus_index = -1
        self.scale = 1.0
        self.offset = (0.0, 0.0)
        self._pending = None
        self._bg_photo = None
        self._bg_size = None
        self._radar_angle = 0.0
        self._compass_angle = 0.0
        self._elapsed = 0.0
        self._last_tick = None
        self._animation_job = None
        self._alive = True
        self._press_times: dict[str, float] = {}
        self._hover_amt: dict[str, float] = {}
        self._trace_ids = []

        self._build_controls()

        self.bind('<Configure>', lambda e: self.schedule())
        self.bind('<Motion>', self._motion)
        self.bind('<Leave>', self._leave)
        self.bind('<Button-1>', self._click)
        self.bind('<Tab>', lambda e: self._focus_next(1))
        self.bind('<Shift-Tab>', lambda e: self._focus_next(-1))
        self.bind('<Return>', self._key_activate)
        self.bind('<space>', self._key_activate)
        self.bind('<FocusOut>', lambda e: self.schedule())
        self.bind('<Map>', self._resume_motion)
        self.bind('<Unmap>', self._pause_motion)
        self.bind('<Destroy>', self._dispose_motion)

        watch_vars = [
            app.v_fps_readout, app.v_rate_readout, app.v_frame_readout,
            app.v_latest_event, app.v_state, app.v_vdd, app.v_hint, app.v_osd,
        ]
        for attr in ('v_usb_speed', 'v_board_theme', 'v_board_orb'):
            v = getattr(app, attr, None)
            if v is not None:
                watch_vars.append(v)
        for var in watch_vars:
            self._trace_ids.append((var, var.trace_add('write', lambda *args: self.schedule())))

    def _build_controls(self):
        a = self.app

        def add(key, title, sub, icon, poly, cmd, center, kind='deck', radius=0, badge=None):
            ctrl = SceneControl(self, key, title, sub, icon, poly, cmd, center,
                                kind=kind, radius=radius, badge=badge)
            self.controls.append(ctrl)
            return ctrl

        # --- LEFT WING: KanColle-inspired Home-Port Compass Rosette ---
        cx, cy = 258.0, 368.0
        a.run_cv = add(
            'run', '开始投屏', 'SORTIE · LINK', 'run',
            circle_poly(cx, cy, 86, 36), a._toggle_run, (cx, cy),
            kind='sortie', radius=86
        )

        # 5 Orbiting naval command petals around the central compass
        petals = [
            ('screen', '扩展副屏', 'EXTEND',  'screen', (258, 174), lambda: a._set_mode('screen'), True),
            ('mirror', '桌面镜像', 'MIRROR',  'mirror', (110, 276), lambda: a._set_mode('mirror'), True),
            ('test',   '信号测试', 'PATTERN', 'test',   (110, 460), lambda: a._set_mode('test'),   True),
            ('music',  '音乐空间', 'MUSIC',   'music',  (406, 276), a._toggle_music,               False),
            ('report', '航行日志', 'LOGBOOK', 'report', (406, 460), a._toggle_log,                 False),
        ]
        a.mode_btns = {}
        for key, title, sub, icon, center, cmd, is_mode in petals:
            poly = hex_petal(center[0], center[1], 72, 42)
            btn = add(key, title, sub, icon, poly, cmd, center, kind='petal')
            if is_mode:
                a.mode_btns[key] = btn

        # --- RIGHT WING: Modular Bridge Instrument Rack ---
        a.orient_btns = {}
        # Deck 1: Orientation & OSD (2x2)
        d1 = [
            ('portrait',  '竖屏摆放', 'PORTRAIT',        'portrait',  (954, 128, 1092, 198), lambda: a._set_layout('portrait')),
            ('land_rot',  '横屏旋转', 'ROTATE 90°/270°', 'land_rot',  (1102, 128, 1240, 198), lambda: a._set_layout('land_rot')),
            ('land_flat', '横屏适应', 'FIT PANEL',       'land_flat', (954, 208, 1092, 278), lambda: a._set_layout('land_flat')),
            ('osd',       '屏显 OSD', 'OSD METRICS',     'osd',       (1102, 208, 1240, 278), a._toggle_osd),
        ]
        for key, title, sub, icon, (x0, y0, x1, y1), cmd in d1:
            btn = add(key, title, sub, icon, chamfer_rect(x0, y0, x1, y1, 9),
                      cmd, ((x0 + x1) / 2, (y0 + y1) / 2), kind='deck')
            if key in a.LAYOUT_PRESETS:
                a.orient_btns[key] = btn

        # Deck 2: On-Board Theme & Floating Orb Remote Control (2x1)
        theme_cmd = getattr(a, '_toggle_board_theme', lambda: None)
        orb_cmd = getattr(a, '_toggle_board_orb', lambda: None)
        d2 = [
            ('theme', '切换主题', 'ANCHOR ⇄ AETHER', 'theme', (954, 326, 1092, 398), theme_cmd),
            ('orb',   '悬浮球',   'BOARD ORB',       'orb',   (1102, 326, 1240, 398), orb_cmd),
        ]
        for key, title, sub, icon, (x0, y0, x1, y1), cmd in d2:
            add(key, title, sub, icon, chamfer_rect(x0, y0, x1, y1, 9),
                cmd, ((x0 + x1) / 2, (y0 + y1) / 2), kind='deck')

        # Deck 3: Setup Wizard, VDD & System Utilities (2x2 + full-width bottom)
        wiz_cmd = getattr(a, '_open_onboarding_wizard', a.check_vdd)
        d3 = [
            ('wizard',   '首次向导', 'FIRST-RUN GUIDE', 'wizard',   (954, 444, 1092, 510), wiz_cmd),
            ('detect',   '重新检测', 'DETECT DEVICE',   'detect',   (1102, 444, 1240, 510), a.check_vdd),
            ('repair',   '修复扩屏', 'REPAIR VDD',      'repair',   (954, 520, 1092, 586), a.enable_vdd),
            ('admin',    '权限管理', 'ADMIN ACCESS',    'admin',    (1102, 520, 1240, 586), a._relaunch_as_admin),
            ('advanced', '高级传输参数', 'FORMAT / FPS / QUALITY',
             'advanced', (954, 594, 1240, 634), a._toggle_adv),
        ]
        for key, title, sub, icon, (x0, y0, x1, y1), cmd in d3:
            add(key, title, sub, icon, chamfer_rect(x0, y0, x1, y1, 8),
                cmd, ((x0 + x1) / 2, (y0 + y1) / 2), kind='deck')

        # --- TOP ADMIRAL BAR quick buttons ---
        top_btns = [
            ('top_wizard',   '向导', 'GUIDE',  'wizard',   (342, 14, 418, 48), wiz_cmd),
            ('top_messages', '日志', 'LOG',    'report',   (426, 14, 502, 48), a._toggle_log),
            ('top_settings', '参数', 'PARAMS', 'advanced', (510, 14, 586, 48), a._toggle_adv),
        ]
        for key, title, sub, icon, (x0, y0, x1, y1), cmd in top_btns:
            add(key, title, sub, icon, chamfer_rect(x0, y0, x1, y1, 6),
                cmd, ((x0 + x1) / 2, (y0 + y1) / 2), kind='top')

        a.lbl_orient_note = SceneCaption(self)
        a.lbl_hint = SceneCaption(self)
        a.lbl_vdd = SceneCaption(self)

    # ---------- Coordinate Mapping ----------
    def _update_transform(self):
        cw = max(1, self.winfo_width())
        ch = max(1, self.winfo_height())
        if cw <= 2 or ch <= 2:
            cw, ch = 1280, 720
        s = min(cw / self.DESIGN_W, ch / self.DESIGN_H)
        ox = (cw - self.DESIGN_W * s) * 0.5
        oy = (ch - self.DESIGN_H * s) * 0.5
        self.scale = s
        self.offset = (ox, oy)
        return cw, ch

    def to_screen(self, x, y):
        ox, oy = self.offset
        return ox + x * self.scale, oy + y * self.scale

    def to_design(self, sx, sy):
        ox, oy = self.offset
        s = max(1e-4, self.scale)
        return (sx - ox) / s, (sy - oy) / s

    def _pts(self, poly):
        out = []
        ox, oy = self.offset
        s = self.scale
        for x, y in poly:
            out.append(ox + x * s)
            out.append(oy + y * s)
        return out

    def _font(self, size, bold=False, mono=False):
        fam = self.th.F_MONO if mono else self.th.F_UI
        px = max(9, int(round(size * self.scale)))
        return (fam, -px, 'bold') if bold else (fam, -px)

    # ---------- Scheduling & Animation ----------
    def schedule(self):
        if self._alive and self._pending is None and self.winfo_exists():
            self._pending = self.after_idle(self.redraw)

    def _resume_motion(self, event=None):
        if event is not None and event.widget is not self:
            return
        if self._alive and self._animation_job is None:
            self._last_tick = time.perf_counter()
            self._animation_job = self.after(33, self._animate)

    def _pause_motion(self, event=None):
        if event is not None and event.widget is not self:
            return
        if self._animation_job is not None:
            self.after_cancel(self._animation_job)
            self._animation_job = None
        self._last_tick = None

    def _dispose_motion(self, event):
        if event.widget is not self:
            return
        self._alive = False
        self._pause_motion()
        if self._pending is not None:
            self.after_cancel(self._pending)
            self._pending = None
        for var, trace in self._trace_ids:
            try:
                var.trace_remove('write', trace)
            except Exception:
                pass
        self._trace_ids.clear()

    def _animate(self):
        self._animation_job = None
        if not self._alive or not self.winfo_exists():
            return
        now = time.perf_counter()
        dt = min(0.08, now - (self._last_tick or now))
        self._last_tick = now
        self._elapsed += dt
        self._radar_angle = (self._radar_angle + dt * 38.0) % 360.0
        self._compass_angle = (self._compass_angle + dt * (22.0 if self.app._running else 6.0)) % 360.0

        # Smooth hover animation & lightweight dynamic layer updates only
        self._update_dynamic_layers()
        self._animation_job = self.after(33, self._animate)

    def _update_dynamic_layers(self):
        """Update only lightweight vector elements (radar sweep + compass ticks) at ~30 Hz."""
        if not self.find_withtag('radar_sweep'):
            return
        # Update radar sweep hand around center viewport (665, 355)
        rcx, rcy = self.to_screen(665.0, 355.0)
        rad = math.radians(self._radar_angle)
        r = 148.0 * self.scale
        x1 = rcx + math.cos(rad) * r
        y1 = rcy + math.sin(rad) * r
        self.coords('radar_sweep', rcx, rcy, x1, y1)
        # Trailing sector arc behind the clockwise sweep hand (Tk uses CCW degrees from +X)
        start_deg = (-self._radar_angle) % 360.0
        self.itemconfigure('radar_arc', start=start_deg)

        # Rotate compass pointer on the sortie centerpiece
        lcx, lcy = self.to_screen(258.0, 368.0)
        cr = 97.0 * self.scale
        ca = math.radians(self._compass_angle)
        p0x = lcx + math.cos(ca) * (cr - 5 * self.scale)
        p0y = lcy + math.sin(ca) * (cr - 5 * self.scale)
        p1x = lcx + math.cos(ca) * (cr + 9 * self.scale)
        p1y = lcy + math.sin(ca) * (cr + 9 * self.scale)
        self.coords('compass_needle', p0x, p0y, p1x, p1y)

        # Keep live preview positioned accurately
        if self.app._running:
            px, py = self.to_screen(665.0, 345.0)
            self.app._preview_center = (int(px), int(py))
            if self.app.lbl_preview.winfo_ismapped():
                self.app.lbl_preview.place_configure(x=int(px), y=int(py))

    # ---------- Input Handling ----------
    def _hit(self, sx, sy):
        dx, dy = self.to_design(sx, sy)
        for ctrl in self.controls:
            if ctrl.hit(dx, dy):
                return ctrl
        return None

    def _motion(self, event):
        hit = self._hit(event.x, event.y)
        if hit is not self.hover:
            self.hover = hit
            self.configure(cursor='hand2' if hit else '')
            self.schedule()

    def _leave(self, event):
        if self.hover is not None:
            self.hover = None
            self.configure(cursor='')
            self.schedule()

    def _click(self, event):
        hit = self._hit(event.x, event.y)
        if hit is not None:
            self.focus_set()
            self.focus_index = self.controls.index(hit)
            self._press_times[hit.key] = self._elapsed
            hit._activate()
            self.schedule()

    def _focus_next(self, step):
        if not self.controls:
            return 'break'
        self.focus_index = (self.focus_index + step) % len(self.controls)
        self.schedule()
        return 'break'

    def _key_activate(self, event):
        if 0 <= self.focus_index < len(self.controls):
            self.controls[self.focus_index]._activate()
            self.schedule()

    # ---------- Drawing Helpers ----------
    def _draw_anchor_emblem(self, cx, cy, r, color=BRASS):
        sx, sy = self.to_screen(cx, cy)
        sr = r * self.scale
        lw = max(1.5, 2.0 * self.scale)
        # Ring at top
        self.create_oval(sx - sr * 0.22, sy - sr * 0.95, sx + sr * 0.22, sy - sr * 0.51,
                         outline=color, width=lw)
        # Shaft
        self.create_line(sx, sy - sr * 0.51, sx, sy + sr * 0.78, fill=color, width=lw)
        # Crossbar
        self.create_line(sx - sr * 0.48, sy - sr * 0.24, sx + sr * 0.48, sy - sr * 0.24,
                         fill=color, width=lw)
        # Fluke arc
        self.create_arc(sx - sr * 0.72, sy - sr * 0.15, sx + sr * 0.72, sy + sr * 0.85,
                        start=200, extent=140, style='arc', outline=color, width=lw)

    def _draw_top_bar(self):
        a = self.app
        # Brand Emblem + Title (zero copyright reference)
        self._draw_anchor_emblem(34, 31, 14, BRASS)
        x, y = self.to_screen(60, 22)
        self.create_text(x, y, text='THE HUB · 舰桥控制台', anchor='w',
                         fill=IVORY, font=self._font(18, bold=True))
        x2, y2 = self.to_screen(60, 44)
        self.create_text(x2, y2, text='ANCHORAGE BRIDGE V3 · G32 USB DISPLAY', anchor='w',
                         fill=BRASS_DIM, font=self._font(10, mono=True))

        # KanColle Home-Port inspired 4-slot Resource / Telemetry Bar (right side)
        usb_txt = getattr(a, 'v_usb_speed', None)
        usb_val = usb_txt.get() if usb_txt is not None else '检测中'
        slots = [
            ('帧率 FPS', a.v_fps_readout.get(),   CYAN),
            ('带宽 RATE', a.v_rate_readout.get(),  BRASS),
            ('帧耗 FRAME', a.v_frame_readout.get(), IVORY),
            ('USB 链路', usb_val,                  EMERALD if '高速' in usb_val else BRASS),
        ]
        x_start = 626.0
        slot_w = 154.0
        for idx, (label, val, col) in enumerate(slots):
            sx0 = x_start + idx * (slot_w + 8)
            sx1 = sx0 + slot_w
            pts = self._pts(chamfer_rect(sx0, 10, sx1, 52, 6))
            self.create_polygon(pts, fill='#112231', outline='#2a4b63', width=1)
            # Tiny brass diamond indicator
            dx, dy = self.to_screen(sx0 + 13, 31)
            dr = 3.5 * self.scale
            self.create_polygon(dx, dy - dr, dx + dr, dy, dx, dy + dr, dx - dr, dy,
                                fill=col, outline='')
            lx, ly = self.to_screen(sx0 + 24, 21)
            self.create_text(lx, ly, text=label, anchor='w', fill=SLATE_TEXT,
                             font=self._font(9, mono=True))
            vx, vy = self.to_screen(sx0 + 24, 39)
            self.create_text(vx, vy, text=val or '—', anchor='w', fill=col,
                             font=self._font(13, bold=True, mono=True))

    def _draw_center_viewport(self):
        a = self.app
        cx, cy = 665.0, 345.0

        # Outer chamfered radar / viewport frame
        frame_poly = chamfer_rect(510, 96, 820, 616, 18)
        self.create_polygon(self._pts(frame_poly), fill='#0d1a26',
                            outline=CYAN_DIM if a._running else '#24455c', width=1.5)

        # Header strip inside viewport
        hx, hy = self.to_screen(528, 114)
        mode_name = {'screen': '扩展副屏', 'mirror': '桌面镜像', 'test': '测试信号'}.get(a.v_mode.get(), '待机')
        state_lbl = '● LIVE LINK · 投屏运行中' if a._running else '◇ STANDBY · 舰桥待命中'
        self.create_text(hx, hy, text=state_lbl, anchor='w',
                         fill=EMERALD if a._running else BRASS,
                         font=self._font(11, bold=True, mono=True))
        rx, ry = self.to_screen(802, 114)
        self.create_text(rx, ry, text=mode_name, anchor='e',
                         fill=CYAN, font=self._font(11, bold=True))

        # Live radar visual when NOT streaming
        rcx, rcy = self.to_screen(cx, cy + 10)
        if not a._running:
            for r_deg, col in ((148, '#1e3e54'), (104, '#244a62'), (58, '#2b5570')):
                sr = r_deg * self.scale
                self.create_oval(rcx - sr, rcy - sr, rcx + sr, rcy + sr, outline=col, width=1)
            # Crosshairs
            sr = 156 * self.scale
            self.create_line(rcx - sr, rcy, rcx + sr, rcy, fill='#193549', width=1)
            self.create_line(rcx, rcy - sr, rcx, rcy + sr, fill='#193549', width=1)
            # Rotating radar sweep arc + hand (drawn behind center text)
            arc_r = 148 * self.scale
            start_deg = (-self._radar_angle) % 360.0
            self.create_arc(rcx - arc_r, rcy - arc_r, rcx + arc_r, rcy + arc_r,
                            start=start_deg, extent=40, fill='#163d4f', outline='',
                            stipple='gray25', tags='radar_arc')
            rad = math.radians(self._radar_angle)
            self.create_line(rcx, rcy, rcx + math.cos(rad) * arc_r, rcy + math.sin(rad) * arc_r,
                             fill='#398fa0', width=max(1.5, 1.8 * self.scale), tags='radar_sweep')
            # Center anchor mark & text (above radar sweep)
            self._draw_anchor_emblem(cx, cy - 26, 26, BRASS)
            tx, ty = self.to_screen(cx, cy + 28)
            self.create_text(tx, ty, text='THE HUB · V3', fill=IVORY,
                             font=self._font(20, bold=True))
            sx, sy = self.to_screen(cx, cy + 54)
            theme_var = getattr(a, 'v_board_theme', None)
            orb_var = getattr(a, 'v_board_orb', None)
            sub_txt = f"板端主题: {theme_var.get() if theme_var else 'ANCHOR'}  |  浮球: {orb_var.get() if orb_var else '开'}"
            self.create_text(sx, sy, text=sub_txt, fill=CYAN, font=self._font(11))
            hx2, hy2 = self.to_screen(cx, cy + 80)
            self.create_text(hx2, hy2, text='点击左侧罗盘「出击 · 开始投屏」即可连接副屏',
                             fill=SLATE_TEXT, font=self._font(11))
        else:
            # Keep invisible tags so _update_dynamic_layers stays synced cleanly
            self.create_line(rcx, rcy, rcx, rcy, fill='', tags='radar_sweep')
            self.create_arc(rcx, rcy, rcx, rcy, start=0, extent=1, outline='', tags='radar_arc')
            px, py = self.to_screen(cx, cy)
            a._preview_center = (int(px), int(py))
            if a.lbl_preview.winfo_ismapped():
                a.lbl_preview.place_configure(x=int(px), y=int(py))

        # Viewport footer metrics (Format, Orientation, OSD)
        fx, fy = self.to_screen(528, 594)
        osd_name = a.OSD_NAMES.get(a.v_osd.get(), '关')
        fmt_name = a.v_fmt.get().upper()
        orient_note = (a.lbl_orient_note.text or a.v_orient.get()).splitlines()[0]
        self.create_text(fx, fy, text=f'编码 {fmt_name} · OSD {osd_name}', anchor='w',
                         fill=SLATE_TEXT, font=self._font(10, mono=True))
        fx2, fy2 = self.to_screen(802, 594)
        self.create_text(fx2, fy2, text=orient_note[:28], anchor='e',
                         fill=BRASS_DIM, font=self._font(10))

    def _draw_left_rosette_frame(self):
        """KanColle-inspired orbital rings connecting the 5 command petals to the compass core."""
        lcx, lcy = self.to_screen(258.0, 368.0)
        # Brass outer bezel ring around the sortie centerpiece
        for r, col, w in ((98, BRASS_DIM, 2.0), (106, '#26495f', 1.0)):
            sr = r * self.scale
            self.create_oval(lcx - sr, lcy - sr, lcx + sr, lcy + sr, outline=col, width=w)
        # Orbiting compass needle on outer bezel
        ca = math.radians(self._compass_angle)
        cr = 97.0 * self.scale
        self.create_line(
            lcx + math.cos(ca) * (cr - 5 * self.scale),
            lcy + math.sin(ca) * (cr - 5 * self.scale),
            lcx + math.cos(ca) * (cr + 9 * self.scale),
            lcy + math.sin(ca) * (cr + 9 * self.scale),
            fill=BRASS, width=max(2, int(2.6 * self.scale)), tags='compass_needle'
        )
        # Subtle label under rosette
        lx, ly = self.to_screen(258, 578)
        self.create_text(lx, ly, text='母港出击罗盘 · COMMAND ROSETTE',
                         fill=BRASS_DIM, font=self._font(10, mono=True))
        vx, vy = self.to_screen(258, 602)
        vdd_txt = a_vdd = self.app.v_vdd.get()
        vdd_col = EMERALD if ('就绪' in a_vdd or '正常' in a_vdd or '已启用' in a_vdd) else BRASS
        self.create_text(vx, vy, text=f'虚拟屏状态：{vdd_txt}',
                         fill=vdd_col, font=self._font(11))

    def _draw_right_rack_headers(self):
        headers = [
            (954, 108, '01 · 屏幕方位与屏显', 'DISPLAY & OSD'),
            (954, 306, '02 · 板端主题与浮球', 'BOARD HUB REMOTE'),
            (954, 424, '03 · 引导与副屏维护', 'BRIDGE OPERATIONS'),
        ]
        for x, y, zh, en in headers:
            sx, sy = self.to_screen(x, y)
            self.create_text(sx, sy, text=zh, anchor='w', fill=BRASS,
                             font=self._font(11, bold=True))
            ex, ey = self.to_screen(1240, y)
            self.create_text(ex, ey, text=en, anchor='e', fill='#4d738c',
                             font=self._font(9, mono=True))

    def _draw_control(self, ctrl: SceneControl, focused: bool):
        a = self.app
        hovered = (ctrl is self.hover)
        selected = ctrl._sel
        pts = self._pts(ctrl.points)
        cx, cy = self.to_screen(*ctrl.center)

        if ctrl.kind == 'sortie':
            # Central KanColle-inspired Brass Compass Sortie Button
            running = a._running
            fill = '#3b1e1b' if running else ('#2a3a30' if hovered else '#1c2f3b')
            ring = CORAL if running else (BRASS if hovered else '#c8a65a')
            inner_ring = '#f49b84' if running else ('#fff0be' if hovered else CYAN_DIM)
            self.create_polygon(pts, fill=fill, outline=ring,
                                width=max(2.5, 3.2 * self.scale))
            sr = (ctrl.radius - 10) * self.scale
            self.create_oval(cx - sr, cy - sr, cx + sr, cy + sr,
                             outline=inner_ring, width=max(1, 1.4 * self.scale))
            # Cardinal ticks inside compass button
            for deg in (0, 90, 180, 270):
                rad = math.radians(deg)
                r0 = (ctrl.radius - 15) * self.scale
                r1 = (ctrl.radius - 6) * self.scale
                self.create_line(cx + math.cos(rad) * r0, cy + math.sin(rad) * r0,
                                 cx + math.cos(rad) * r1, cy + math.sin(rad) * r1,
                                 fill=ring, width=max(1.5, 2 * self.scale))
            main_txt = '停泊归港' if running else '出击投屏'
            sub_txt = 'STOP STREAM' if running else 'START STREAM'
            tag_txt = '点击断开副屏' if running else '点击连接副屏'
            self.create_text(cx, cy - 16 * self.scale, text=main_txt,
                             fill=CORAL if running else BRASS,
                             font=self._font(21, bold=True))
            self.create_text(cx, cy + 12 * self.scale, text=sub_txt,
                             fill=IVORY, font=self._font(10, bold=True, mono=True))
            self.create_text(cx, cy + 32 * self.scale, text=tag_txt,
                             fill=SLATE_TEXT, font=self._font(10))
            return

        if ctrl.kind == 'petal':
            fill = '#1f455c' if selected else (NAVY_HOVER if hovered else '#14293a')
            outline = BRASS if selected else (CYAN if hovered else '#345d78')
            w = max(1.8, (2.4 if (selected or hovered) else 1.4) * self.scale)
            self.create_polygon(pts, fill=fill, outline=outline, width=w)
            if selected:
                # Active pennant indicator dot
                dx, dy = self.to_screen(ctrl.center[0], ctrl.center[1] - 25)
                dr = 3.5 * self.scale
                self.create_oval(dx - dr, dy - dr, dx + dr, dy + dr, fill=BRASS, outline='')
            self.create_text(cx, cy - 7 * self.scale, text=ctrl.title,
                             fill=BRASS if selected else IVORY,
                             font=self._font(14, bold=True))
            self.create_text(cx, cy + 14 * self.scale, text=ctrl.subtitle,
                             fill=CYAN if (selected or hovered) else SLATE_TEXT,
                             font=self._font(9, mono=True))
            if focused:
                self.create_polygon(pts, fill='', outline=BRASS, width=1.5, dash=(4, 3))
            return

        if ctrl.kind == 'top':
            fill = '#1e3c52' if hovered else '#122434'
            outline = BRASS if hovered else '#2d536d'
            self.create_polygon(pts, fill=fill, outline=outline, width=1.2)
            self.create_text(cx, cy, text=ctrl.title,
                             fill=BRASS if hovered else IVORY,
                             font=self._font(12, bold=True))
            return

        # Default: Right-Wing Bridge Deck Card
        # Dynamic subtitles for live controls (theme / orb / osd)
        title = ctrl.title
        sub = ctrl.subtitle
        accent = BRASS if selected else (CYAN if hovered else '#315772')
        if ctrl.key == 'land_rot' and selected:
            deg = a.v_rotate.get()
            title = f'横屏 {deg}°'
            nxt = '270°' if deg == '90' else '90°'
            sub = f'再点切换 {nxt}'
        elif ctrl.key == 'osd' and a.v_osd.get() != 0:
            selected = True
            accent = BRASS
            sub = f"当前: {a.OSD_NAMES.get(a.v_osd.get(), '开')}"
        elif ctrl.key == 'theme':
            tv = getattr(a, 'v_board_theme', None)
            if tv is not None:
                sub = f"当前: {tv.get()}"
        elif ctrl.key == 'orb':
            ov = getattr(a, 'v_board_orb', None)
            if ov is not None:
                sub = f"状态: {ov.get()}"
        elif ctrl.key == 'wizard':
            accent = BRASS if hovered else BRASS_DIM

        fill = '#1d3e54' if selected else (NAVY_HOVER if hovered else NAVY_CARD)
        w = max(1.4, (2.2 if selected else 1.3) * self.scale)
        self.create_polygon(pts, fill=fill, outline=accent, width=w)

        if ctrl.key == 'advanced':
            self.create_text(cx, cy, text=f'{title}   ·   {sub}',
                             fill=BRASS if hovered else IVORY,
                             font=self._font(11, bold=True))
        else:
            # Left vertical status bar inside deck card
            x0, y0, x1, y1 = ctrl.bounds()
            bx0, by0 = self.to_screen(x0 + 6, y0 + 10)
            bx1, by1 = self.to_screen(x0 + 9, y1 - 10)
            self.create_rectangle(bx0, by0, bx1, by1,
                                  fill=BRASS if selected else (CYAN if hovered else '#2c536d'),
                                  outline='')
            self.create_text(cx + 3 * self.scale, cy - 9 * self.scale, text=title,
                             fill=BRASS if selected else IVORY,
                             font=self._font(13, bold=True))
            self.create_text(cx + 3 * self.scale, cy + 13 * self.scale, text=sub,
                             fill=CYAN if (selected or hovered) else SLATE_TEXT,
                             font=self._font(9, mono=True))
        if focused:
            self.create_polygon(pts, fill='', outline=BRASS, width=1.5, dash=(4, 3))

    def _draw_bottom_bar(self):
        a = self.app
        lx, ly = self.to_screen(22, 693)
        self.create_text(lx, ly, text=a.v_latest_event.get() or '◆ THE HUB V3 · 舰桥待命',
                         anchor='w', fill=IVORY, font=self._font(11))
        rx, ry = self.to_screen(1258, 693)
        hint = a.lbl_hint.text or a.v_hint.get() or '首次接入？点击右侧「首次向导」完成 1 分钟配置'
        self.create_text(rx, ry, text=hint[:62], anchor='e',
                         fill=SLATE_TEXT, font=self._font(10))

    def redraw(self):
        self._pending = None
        if not self._alive or not self.winfo_exists():
            return
        cw, ch = self._update_transform()

        # Rebuild static rasterized nautical backdrop only on window resize
        if self._bg_size != (cw, ch):
            bg_img = _build_nautical_backdrop(cw, ch)
            self._bg_photo = ImageTk.PhotoImage(bg_img)
            self._bg_size = (cw, ch)

        self.delete('all')
        self.create_image(0, 0, image=self._bg_photo, anchor='nw')
        self._draw_top_bar()
        self._draw_left_rosette_frame()
        self._draw_center_viewport()
        self._draw_right_rack_headers()
        for idx, ctrl in enumerate(self.controls):
            self._draw_control(ctrl, focused=(idx == self.focus_index))
        self._draw_bottom_bar()

        if self._animation_job is None:
            self._resume_motion()
