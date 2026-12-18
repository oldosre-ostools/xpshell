#!/usr/bin/env python3
"""Turns RetroBar's taskbar themes (XAML) into xpshell's common/retrobar_data.inc.

RetroBar (https://github.com/dremin/RetroBar, Apache License 2.0) describes each taskbar
style as WPF resources: brushes, and control templates made of nested Borders. This script
resolves a theme the way WPF would (System.xaml, then the theme's merged dictionaries, then
the theme), evaluates the templates of the taskbar, tray, task buttons, Start button and tray
toggle for each visual state, and writes the result as flat C++ tables that
common/retrobar.cpp paints:

  brushes  solid, linear and radial gradients (WPF semantics), the classic checkerboard
  nodes    one per Border / ContentPresenter, with margin, padding, border thickness,
           corner radius, border brush and background, in tree order
  themes   per state, the root node of each part, plus fonts, colours and metrics

Start buttons that RetroBar draws from bitmaps (the XP pills, the Vista orb, Longhorn's
button) are not copied: the script records only the bitmap's colours, sampled down its
middle, and xpshell draws its own shape from them.

usage: retrobar_gen.py RetroBar/RetroBar > common/retrobar_data.inc
"""
import os
import sys
import xml.etree.ElementTree as ET

try:
    from PIL import Image
except ImportError:
    Image = None

X = '{http://schemas.microsoft.com/winfx/2006/xaml}'

THEMES = [
    # (name in xpshell, RetroBar file, family)
    ('Windows 95-98', 'Windows 95-98.xaml', 'classic'),
    ('Windows Me', 'Windows Me.xaml', 'classic'),
    ('Windows 2000', 'Windows 2000.xaml', 'classic'),
    ('Windows XP Classic', 'Windows XP Classic.xaml', 'classic'),
    ('Windows Vista Classic', 'Windows Vista Classic.xaml', 'classic'),
    ('Watercolor', 'Watercolor.xaml', 'watercolor'),
    ('Windows XP Blue', 'Windows XP Blue.xaml', 'xp'),
    ('Windows XP Olive Green', 'Windows XP Olive Green.xaml', 'xp'),
    ('Windows XP Silver', 'Windows XP Silver.xaml', 'xp'),
    ('Windows XP Royale', 'Windows XP Royale.xaml', 'xp'),
    ('Windows XP Royale Noir', 'Windows XP Royale Noir.xaml', 'xp'),
    ('Windows XP Embedded', 'Windows XP Embedded Style.xaml', 'xp'),
    ('Windows XP Zune', 'Windows XP Zune Style.xaml', 'xp'),
    ('Windows Longhorn Aero', 'Windows Longhorn Aero.xaml', 'longhorn'),
    ('Windows Vista Aero', 'Windows Vista Aero.xaml', 'vista'),
    ('Windows Vista Basic', 'Windows Vista Basic.xaml', 'vista'),
]

STRINGS = {'start_text': 'Start', 'start_text_xp': 'start', 'start_text_xp_font_family': 'Franklin Gothic'}

NAMED = {'transparent': 0x00ffffff, 'white': 0xffffffff, 'black': 0xff000000, 'red': 0xffff0000,
         'gray': 0xff808080, 'grey': 0xff808080, 'silver': 0xffc0c0c0, 'navy': 0xff000080}


def tag(e):
    return e.tag.split('}')[-1]


def key(e):
    return e.get(X + 'Key')


def parse_color(s):
    s = s.strip()
    if s.lower() in NAMED:
        return NAMED[s.lower()]
    if s.startswith('#'):
        h = s[1:]
        if len(h) == 3:
            h = ''.join(c * 2 for c in h)
        if len(h) == 6:
            return 0xff000000 | int(h, 16)
        if len(h) == 8:
            return int(h, 16)
    return None


def nums(s, n=None):
    v = [float(x) for x in s.replace(',', ' ').split()]
    if n == 4:
        if len(v) == 1:
            v = v * 4
        elif len(v) == 2:
            v = [v[0], v[1], v[0], v[1]]
    return v


class Dict:
    """One theme's resources, resolved through System.xaml and merged dictionaries."""

    def __init__(self, root, file):
        self.root = root
        self.layers = []      # [(file, {key: element})] from base to theme
        self.load('System.xaml')
        self.load(file)

    def load(self, file, seen=None):
        seen = seen or set()
        if file in seen:
            return
        seen.add(file)
        tree = ET.parse(os.path.join(self.root, 'Themes', file)).getroot()
        for m in tree.iter():
            if tag(m) == 'ResourceDictionary' and m.get('Source'):
                self.load(m.get('Source'), seen)
        res = {}
        for e in tree:
            k = key(e)
            if k:
                res[k] = e
        self.layers.append((file, res))

    def get(self, k, before=None):
        layers = self.layers if before is None else self.layers[:before]
        for i in range(len(layers) - 1, -1, -1):
            if k in layers[i][1]:
                return layers[i][1][k], i
        return None, -1


class Gen:
    def __init__(self, root):
        self.root = root
        self.stops = []
        self.brushes = [('none',)]
        self.brush_ids = {}
        self.nodes = []
        self.images = []         # embedded bitmaps (file names in RetroBar/Resources)
        self.image_ids = {}
        self.path_pts = []       # polygon points of Path elements (x, y pairs)

    # ---- brushes ------------------------------------------------------------------------

    def add_brush(self, b):
        k = repr(b)
        if k not in self.brush_ids:
            self.brush_ids[k] = len(self.brushes)
            self.brushes.append(b)
        return self.brush_ids[k]

    def stops_of(self, d, e):
        out = []
        for s in e.iter():
            if tag(s) == 'GradientStop':
                c = self.color(d, s.get('Color', 'Transparent'))
                out.append((float(s.get('Offset', '0')), c if c is not None else 0))
        out.sort(key=lambda t: t[0])
        return out

    def color(self, d, s):
        if s is None:
            return None
        s = s.strip()
        if s.startswith('{'):
            k = s.strip('{}').split()[-1]
            e, _ = d.get(k)
            if e is None:
                return None
            if tag(e) == 'Color':
                return parse_color(e.text or '')
            if tag(e) == 'SolidColorBrush':
                return self.color(d, e.get('Color'))
            return None
        return parse_color(s)

    def brush(self, d, v, ctx=None):
        """A brush id for an attribute value or brush element; 0 for none/transparent."""
        if v is None:
            return 0
        if isinstance(v, str):
            v = v.strip()
            if v in ('{x:Null}', ''):
                return 0
            if v.startswith('{TemplateBinding'):
                prop = v.strip('{}').split()[-1]
                return self.brush(d, (ctx or {}).get(prop))
            if v.startswith('{'):
                k = v.strip('{}').split()[-1]
                e, _ = d.get(k)
                if e is None:
                    return 0
                return self.brush(d, e)
            c = parse_color(v)
            if c is None or (c >> 24) == 0:
                return 0
            return self.add_brush(('solid', c))
        t = tag(v)
        op = float(v.get('Opacity', '1'))
        if t == 'SolidColorBrush':
            c = self.color(d, v.get('Color', 'Transparent'))
            if c is None:
                return 0
            a = int(round((c >> 24) * op))
            if a == 0:
                return 0
            return self.add_brush(('solid', (a << 24) | (c & 0xffffff)))
        if t == 'LinearGradientBrush':
            sp = nums(v.get('StartPoint', '0,0'))
            ep = nums(v.get('EndPoint', '1,1'))
            absolute = v.get('MappingMode', 'RelativeToBoundingBox') == 'Absolute'
            st = self.stops_of(d, v)
            return self.add_brush(('linear', sp[0], sp[1], ep[0], ep[1], 1 if absolute else 0, op, tuple(st)))
        if t == 'RadialGradientBrush':
            c = nums(v.get('Center', '0.5,0.5'))
            o = nums(v.get('GradientOrigin', v.get('Center', '0.5,0.5')))
            rx = float(v.get('RadiusX', '0.5'))
            ry = float(v.get('RadiusY', '0.5'))
            st = self.stops_of(d, v)
            return self.add_brush(('radial', o[0], o[1], c[0], c[1], rx, ry, op, tuple(st)))
        if t == 'DrawingBrush':
            # the classic checkerboard (pressed / active task buttons, Show Desktop)
            g = next((x for x in v.iter() if tag(x) == 'GeometryDrawing'), None)
            c = self.color(d, self.attr_brush_color(d, g.get('Brush'))) if g is not None else None
            alt = 1 if g is not None and g.get('Geometry', '').startswith('M0') else 0
            return self.add_brush(('checker', c or 0xffffffff, alt))
        if t == 'ImageBrush':
            img = self.image_res(d, v.get('ImageSource', ''))
            vb = nums(v.get('Viewbox', '0,0,1,1'))
            if img < 0:
                return 0
            stretch = {'None': 0, 'Fill': 1, 'Uniform': 2, 'UniformToFill': 3}.get(v.get('Stretch', 'Fill'), 1)
            return self.add_brush(('image', img, vb[0], vb[1], vb[2], vb[3], stretch))
        for b in v:   # <Border.Background><LinearGradientBrush .../></Border.Background>
            return self.brush(d, b, ctx)
        return 0

    def attr_brush_color(self, d, s):
        if s and s.startswith('{'):
            k = s.strip('{}').split()[-1]
            e, _ = d.get(k)
            if e is not None and tag(e) == 'SolidColorBrush':
                return e.get('Color')
        return s

    def image(self, uri):
        name = os.path.basename(uri)
        if name not in self.image_ids:
            self.image_ids[name] = len(self.images)
            self.images.append(name)
        return self.image_ids[name]

    def image_res(self, d, v):
        """Index of the bitmap a resource reference ({DynamicResource StartIconImage}) names, or -1."""
        if not v:
            return -1
        if isinstance(v, str) and v.startswith('{'):
            e, _ = d.get(v.strip('{}').split()[-1])
            if e is None or not e.get('UriSource'):
                return -1
            return self.image(e.get('UriSource'))
        if isinstance(v, str) and v.endswith('.png'):
            return self.image(v)
        return -1

    def geometry(self, d, v):
        """Points of a polygon geometry (M/L/H/V/Z, absolute or relative) as (x, y) pairs."""
        if v is None:
            return []
        if v.startswith('{'):
            e, _ = d.get(v.strip('{}').split()[-1])
            v = (e.text or '') if e is not None else ''
        toks = v.replace(',', ' ').replace('M', ' M ').replace('m', ' m ').replace('L', ' L ').replace('l', ' l ') \
            .replace('H', ' H ').replace('h', ' h ').replace('V', ' V ').replace('v', ' v ').replace('Z', ' Z ') \
            .replace('z', ' Z ').split()
        pts, x, y, cmd, i = [], 0.0, 0.0, 'M', 0
        while i < len(toks):
            tk = toks[i]
            if tk in 'MmLlHhVvZ':
                cmd = tk
                i += 1
                if tk == 'Z':
                    continue
                continue
            if cmd in 'MLml':
                nx, ny = float(toks[i]), float(toks[i + 1])
                i += 2
                if cmd in 'ml':
                    nx += x
                    ny += y
                x, y = nx, ny
            elif cmd in 'Hh':
                x = float(tk) + (x if cmd == 'h' else 0)
                i += 1
            elif cmd in 'Vv':
                y = float(tk) + (y if cmd == 'v' else 0)
                i += 1
            pts.append((x, y))
        return pts

    # ---- styles and templates ----------------------------------------------------------

    def style_chain(self, d, k):
        """Style elements for key k, most-derived first (follows BasedOn)."""
        out = []
        e, i = d.get(k)
        while e is not None:
            out.append(e)
            b = e.get('BasedOn')
            if not b:
                break
            bk = b.strip('{}').split()[-1]
            e2, i2 = d.get(bk, before=i)
            if e2 is None:
                e2, i2 = d.get(bk)
                if e2 is e:
                    break
            e, i = e2, i2
        return out

    def cond_ok(self, c, state):
        b = c.get('Binding', '') or ''
        v = c.get('Value')
        path = b.split('Path=')[-1].split(',')[0].split('}')[0].strip() if 'Path=' in b else ''
        if c.get('Property'):
            path = c.get('Property')
        want = {
            'Orientation': 'Horizontal', 'AppBarEdge': 'Bottom', 'Rows': '1', 'IsLocked': 'True',
            'AppBarMode': 'Normal', 'IsScaled': 'False', 'FlowDirection': 'LeftToRight',
            'HasMaximizedWindow': 'True',
            'IsMouseOver': 'True' if state.get('hover') else 'False',
            'IsPressed': 'True' if state.get('pressed') else 'False',
            'IsChecked': 'True' if state.get('checked') else 'False',
        }
        return path in want and want[path] == v

    def active_triggers(self, triggers, state):
        out = []
        for t in triggers:
            tt = tag(t)
            if tt == 'Trigger':
                if self.cond_ok(t, state):
                    out.append(t)
            elif tt == 'DataTrigger':
                if self.cond_ok(t, state):
                    out.append(t)
            elif tt == 'MultiDataTrigger' or tt == 'MultiTrigger':
                conds = [c for c in t.iter() if tag(c) == 'Condition']
                if conds and all(self.cond_ok(c, state) for c in conds):
                    out.append(t)
        return out

    def setters(self, trig):
        for s in trig.iter():
            if tag(s) == 'Setter':
                yield s

    def setter_value(self, s):
        v = s.get('Value')
        if v is not None:
            return v
        for c in s:
            if tag(c).endswith('.Value'):
                for cc in c:
                    return cc
            else:
                return c
        return None

    def resolve(self, d, k, state):
        """Evaluates style k for a state: (style properties, template root, template overrides)."""
        chain = self.style_chain(d, k)
        props = {}
        template = None
        overrides = {}   # (TargetName, Property) -> value
        for st in reversed(chain):     # base first
            for s in st:
                if tag(s) == 'Setter':
                    p = s.get('Property')
                    val = self.setter_value(s)
                    if p == 'Template':
                        template = val
                    else:
                        props[p] = val
            for s in st:
                if tag(s) == 'Style.Triggers':
                    for t in self.active_triggers(list(s), state):
                        for x in self.setters(t):
                            if x.get('TargetName'):
                                continue
                            props[x.get('Property')] = self.setter_value(x)
        if template is not None:
            trig = next((c for c in template if tag(c) == 'ControlTemplate.Triggers'), None)
            if trig is not None:
                for t in self.active_triggers(list(trig), state):
                    for x in self.setters(t):
                        if x.get('TargetName'):
                            overrides[(x.get('TargetName'), x.get('Property'))] = self.setter_value(x)
                        else:
                            props[x.get('Property')] = self.setter_value(x)
        root = None
        if template is not None:
            root = next((c for c in template if not tag(c).startswith('ControlTemplate.')), None)
        return props, root, overrides

    def thickness(self, d, v, n4=True):
        if v is None:
            return [0, 0, 0, 0]
        if isinstance(v, str) and v.startswith('{'):
            if v.startswith('{TemplateBinding'):
                return None
            e, _ = d.get(v.strip('{}').split()[-1])
            if e is None:
                return [0, 0, 0, 0]
            if tag(e) == 'Thickness':
                return [float(e.get(s, '0')) for s in ('Left', 'Top', 'Right', 'Bottom')] if not (e.text or '').strip() \
                    else nums(e.text, 4)
            if tag(e) == 'CornerRadius':
                return nums(e.text, 4)
            return [0, 0, 0, 0]
        if not isinstance(v, str):
            return [0, 0, 0, 0]
        return nums(v, 4)

    def emit_tree(self, d, e, props, overrides):
        """Appends e's subtree to self.nodes (pre-order); returns its index or -1."""
        t = tag(e)
        name = e.get('Name') or e.get(X + 'Name')

        def attr(p):
            if name and (name, p) in overrides:
                return overrides[(name, p)]
            if p in e.attrib:
                return e.get(p)
            for c in e:   # <Border.Background> element syntax
                if tag(c) == t + '.' + p:
                    for cc in c:
                        return cc
            return None

        def tb(v, prop):
            if isinstance(v, str) and v.startswith('{TemplateBinding'):
                return props.get(v.strip('{}').split()[-1])
            return v

        if t in ('Border', 'Grid', 'StackPanel', 'DockPanel', 'ContentPresenter', 'Rectangle', 'Image', 'Path'):
            if attr('Visibility') == 'Collapsed' and t != 'ContentPresenter':
                return -1
            idx = len(self.nodes)
            node = {
                'kind': {'Border': 0, 'ContentPresenter': 1, 'Rectangle': 3, 'Image': 4, 'Path': 5}.get(t, 2),
                'margin': self.thickness(d, tb(attr('Margin'), 'Margin')) or [0, 0, 0, 0],
                'padding': self.thickness(d, tb(attr('Padding'), 'Padding')) or [0, 0, 0, 0],
                'thick': self.thickness(d, tb(attr('BorderThickness'), 'BorderThickness')) or [0, 0, 0, 0],
                'radius': self.thickness(d, attr('CornerRadius')) or [0, 0, 0, 0],
                'border': self.brush(d, tb(attr('BorderBrush'), 'BorderBrush'), props),
                'bg': self.brush(d, tb(attr('Fill') if t in ('Rectangle', 'Path') else attr('Background'), 'Background'), props),
                'width': float(attr('Width')) if (attr('Width') or '').replace('.', '').isdigit() else 0,
                'height': float(attr('Height')) if (attr('Height') or '').replace('.', '').isdigit() else 0,
                'valign': {'Top': 1, 'Center': 2, 'Bottom': 3}.get(attr('VerticalAlignment') or '', 0),
                'halign': {'Left': 1, 'Center': 2, 'Right': 3}.get(attr('HorizontalAlignment') or '', 0),
                'hidden': 1 if attr('Visibility') == 'Collapsed' else 0,
                'count': 0,
                'image': self.image_res(d, attr('Source')) if t == 'Image' else -1,
                'stretch': {'None': 0, 'Fill': 1, 'Uniform': 2, 'UniformToFill': 3}.get(
                    attr('Stretch') or ('Uniform' if t == 'Image' else 'None'), 2),
                'orient': 0 if t != 'StackPanel' else (1 if attr('Orientation') == 'Horizontal' else 2),
                'flip': 0,
                'p0': 0, 'pn': 0,
            }
            rt = attr('RenderTransform')
            if rt is not None and not isinstance(rt, str):
                st = rt if tag(rt) == 'ScaleTransform' else next((x for x in rt.iter() if tag(x) == 'ScaleTransform'), None)
                if st is not None and float(st.get('ScaleX', '1')) < 0:
                    node['flip'] = 1
            if t == 'Path':
                pts = self.geometry(d, attr('Data'))
                node['p0'] = len(self.path_pts)
                node['pn'] = len(pts)
                self.path_pts += pts
            self.nodes.append(node)
            for c in e:
                if '.' in tag(c):
                    continue
                if self.emit_tree(d, c, props, overrides) >= 0:
                    pass
            node['count'] = len(self.nodes) - idx - 1   # descendants
            return idx
        return -1

    def part(self, d, k, state):
        props, root, ov = self.resolve(d, k, state)
        if root is None:
            return -1, props
        return self.emit_tree(d, root, props, ov), props

    # ---- scalar helpers -------------------------------------------------------------------

    def res_text(self, d, v):
        if v is None:
            return None
        if isinstance(v, str) and v.startswith('{'):
            k = v.strip('{}').split()[-1]
            if k in STRINGS:
                return STRINGS[k]
            e, _ = d.get(k)
            if e is None:
                return None
            return (e.text or '').strip()
        return v if isinstance(v, str) else None

    def fg(self, d, props, default):
        v = props.get('Foreground')
        b = self.brush(d, v)
        if b and self.brushes[b][0] == 'solid':
            return self.brushes[b][1]
        return default

    def shadow(self, d, v):
        if v is None:
            return (0, 0, 0)
        if isinstance(v, str):
            e, _ = d.get(v.strip('{}').split()[-1])
        else:
            e = v
        if e is None or tag(e) != 'DropShadowEffect':
            return (0, 0, 0)
        import math
        c = parse_color(e.get('Color', '#000000')) or 0xff000000
        op = float(e.get('Opacity', '1'))
        c = (int(((c >> 24) & 255) * op) << 24) | (c & 0xffffff)
        depth = float(e.get('ShadowDepth', '5'))
        ang = math.radians(float(e.get('Direction', '315')))
        return (c, round(depth * math.cos(ang), 1), round(-depth * math.sin(ang), 1))

    def theme(self, name, file, family):
        d = Dict(self.root, file)
        out = {'name': name, 'family': family}
        S = lambda **kw: kw
        states = {
            'bar': ('Taskbar', S()),
            'tray': ('Tray', S()),
            'btn': ('TaskButton', S()),
            'btnHot': ('TaskButton', S(hover=True)),
            'btnDown': ('TaskButton', S(hover=True, pressed=True)),
            'act': ('TaskButtonActive', S()),
            'actHot': ('TaskButtonActive', S(hover=True)),
            'flash': ('TaskButtonFlashing', S()),
            'start': ('StartButton', S()),
            'startHot': ('StartButton', S(hover=True)),
            'startDown': ('StartButton', S(checked=True)),
            'toggle': ('TrayToggleButton', S()),
            'toggleHot': ('TrayToggleButton', S(hover=True)),
            'toggleDown': ('TrayToggleButton', S(checked=True)),   # expanded
        }
        roots = {}
        allprops = {}
        for p, (k, st) in states.items():
            roots[p], allprops[p] = self.part(d, k, st)
        out['roots'] = roots

        def num(k, default):
            e, _ = d.get(k)
            try:
                return float((e.text or '').strip()) if e is not None else default
            except ValueError:
                return default

        def thick(k):
            e, _ = d.get(k)
            if e is None:
                return [0, 0, 0, 0]
            return self.thickness(d, '{DynamicResource %s}' % k)

        fam, _ = d.get('GlobalFontFamily')
        out['font'] = (fam.text or 'Tahoma').strip() if fam is not None else 'Tahoma'
        out['fontPx'] = num('GlobalFontSize', 11)
        out['barH'] = num('TaskbarHeight', 28)
        out['taskW'] = num('TaskButtonWidth', 160)
        out['taskMinW'] = num('TaskButtonMinWidth', 45)
        fl = d.get('UseFloatingStartButton')[0]
        out['floating'] = 1 if fl is not None and (fl.text or '').strip() == 'True' else 0
        # the whole orb, drawn in its own window over the top edge of the bar
        out['floatImg'] = self.image_res(d, '{DynamicResource StartButtonImageLarge}') if out['floating'] else -1
        out['btnMargin'] = thick('TaskButtonMargin')
        black = 0xff000000
        out['fg'] = self.fg(d, allprops['btn'], black)
        out['fgHot'] = self.fg(d, allprops['btnHot'], out['fg'])
        out['fgDown'] = self.fg(d, allprops['btnDown'], out['fg'])
        out['fgAct'] = self.fg(d, allprops['act'], out['fg'])
        out['fgFlash'] = self.fg(d, allprops['flash'], out['fg'])
        out['actBold'] = 1 if allprops['act'].get('FontWeight') == 'Bold' else 0
        clock = self.resolve(d, 'Clock', {})[0]
        out['clockFg'] = self.fg(d, clock, self.color(d, '{DynamicResource ClockForeground}') or black)
        out['clockMargin'] = self.thickness(d, clock.get('Margin')) or [8, 0, 8, 0]
        out['clockShadow'] = self.shadow(d, clock.get('Effect'))
        tray = allprops['tray']
        out['trayMargin'] = self.thickness(d, tray.get('Margin')) or [0, 0, 0, 0]

        sp = allprops['start']
        w = sp.get('Width') or sp.get('MinWidth')
        out['startW'] = float(w) if w and w.replace('.', '').isdigit() else 0
        h = sp.get('Height')
        out['startH'] = float(h) if h and h.replace('.', '').isdigit() else 0
        out['startMargin'] = self.thickness(d, sp.get('Margin')) or [0, 0, 0, 0]
        out['startPad'] = self.thickness(d, sp.get('Padding')) or [0, 0, 0, 0]
        out['itemFg'] = self.fg(d, sp, out['fg'])

        lab = self.resolve(d, 'StartLabel', {})[0]
        out['label'] = self.res_text(d, lab.get('Text')) or 'Start'
        lf = self.res_text(d, lab.get('FontFamily'))
        out['labelFont'] = lf or out['font']
        fs = lab.get('FontSize')
        out['labelPx'] = float(fs) if fs and fs.replace('.', '').isdigit() else out['fontPx']
        out['labelItalic'] = 1 if lab.get('FontStyle') == 'Italic' else 0
        out['labelBold'] = 1 if lab.get('FontWeight') == 'Bold' else 0
        out['labelMargin'] = self.thickness(d, lab.get('Margin')) or [0, 0, 0, 0]
        out['labelShadow'] = self.shadow(d, lab.get('Effect'))
        # whether the Start button shows its content at all (the orb buttons hide it)
        start_root = roots['start']
        out['labelShown'] = 0 if start_root < 0 or any(
            n['kind'] == 1 and n['hidden'] for n in self.nodes[start_root:start_root + 1 + self.nodes[start_root]['count']]) else 1

        icon = self.resolve(d, 'StartIcon', {})[0]
        out['icon'] = self.image_res(d, icon.get('Source')) if icon.get('Visibility') != 'Collapsed' else -1
        out['iconMargin'] = self.thickness(d, icon.get('Margin')) or [0, 0, 2, 0]
        iw, ih = icon.get('Width'), icon.get('Height')
        out['iconW'] = float(iw) if iw and iw.replace('.', '').isdigit() else 0
        out['iconH'] = float(ih) if ih and ih.replace('.', '').isdigit() else 0

        tg = allprops['toggle']
        arrow = d.get('ItemButtonForeground')[0]
        out['toggleFg'] = self.color(d, '{DynamicResource TrayToggleArrow}') or \
            self.color(d, '{DynamicResource ItemButtonForeground}') or out['fg']
        out['toggleMargin'] = self.thickness(d, tg.get('Margin')) or [0, 0, 0, 0]
        out['tipBg'] = self.color(d, '{DynamicResource ToolTipBackground}') or 0xffffffe1
        out['tipFg'] = self.color(d, '{DynamicResource ToolTipForeground}') or black
        out['transparent'] = 1 if (d.get('AllowsTransparency')[0] is not None and
                                   (d.get('AllowsTransparency')[0].text or '').strip() == 'True') else 0
        # classic colours, used for the Start menu, menus and dialogs of classic themes
        for k in ('ButtonFace', 'ButtonHighlight', 'ButtonLight', 'ButtonShadow', 'ButtonDarkShadow',
                  'ButtonFlashingFace', 'ButtonForeground', 'InputLanguageBackground'):
            out[k] = self.color(d, '{DynamicResource %s}' % k) or 0
        return out


def cfloat(v):
    s = ('%.4f' % v).rstrip('0').rstrip('.')
    if s in ('', '-0'):
        s = '0'
    return (s if '.' in s else s + '.0') + 'f'


def main():
    root = sys.argv[1]
    g = Gen(root)
    themes = [g.theme(*t) for t in THEMES]
    w = sys.stdout.write
    w('// Generated by tools/retrobar_gen.py from RetroBar\'s themes\n')
    w('// (https://github.com/dremin/RetroBar, Apache License 2.0). Do not edit by hand.\n\n')
    # stops
    stops = []
    blines = []
    for b in g.brushes:
        k = b[0]
        if k == 'none':
            blines.append('{ 0, { 0 }, 0, 0, 0 }')
        elif k == 'solid':
            blines.append('{ 1, { 0 }, 0, 0, 0x%08xu }' % b[1])
        elif k == 'linear':
            s0 = len(stops)
            stops += b[7]
            blines.append('{ 2, { %s, %s, %s, %s, %s, %s }, %d, %d, 0 }' % (
                cfloat(b[1]), cfloat(b[2]), cfloat(b[3]), cfloat(b[4]), cfloat(b[5]), cfloat(b[6]), s0, len(b[7])))
        elif k == 'radial':
            s0 = len(stops)
            stops += b[8]
            blines.append('{ 3, { %s, %s, %s, %s, %s, %s, %s }, %d, %d, 0 }' % (
                cfloat(b[1]), cfloat(b[2]), cfloat(b[3]), cfloat(b[4]), cfloat(b[5]), cfloat(b[6]), cfloat(b[7]), s0, len(b[8])))
        elif k == 'checker':
            blines.append('{ 4, { %s }, 0, 0, 0x%08xu }' % (cfloat(b[2]), b[1]))
        elif k == 'image':
            blines.append('{ 5, { %s, %s, %s, %s, %s, %s }, 0, 0, 0 }' % (
                cfloat(b[1]), cfloat(b[2]), cfloat(b[3]), cfloat(b[4]), cfloat(b[5]), cfloat(b[6])))
    w('static const Stop kStops[] = {\n')
    for at, c in stops or [(0, 0)]:
        w('    { %s, 0x%08xu },\n' % (cfloat(at), c))
    w('};\n\nstatic const Brush kBrushes[] = {\n')
    for l in blines:
        w('    %s,\n' % l)
    w('};\n\nstatic const Node kNodes[] = {\n')
    q = lambda v: '{ ' + ', '.join(cfloat(x) for x in v) + ' }'
    for n in g.nodes:
        w('    { %d, %s, %s, %s, %s, %d, %d, %s, %s, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d },\n' % (
            n['kind'], q(n['margin']), q(n['padding']), q(n['thick']), q(n['radius']), n['border'], n['bg'],
            cfloat(n['width']), cfloat(n['height']), n['valign'], n['halign'], n['hidden'], n['count'],
            n['image'], n['stretch'], n['orient'], n['flip'], n['p0'], n['pn']))
    w('};\n\nstatic const float kPath[] = {\n')
    for x, y in g.path_pts or [(0, 0)]:
        w('    %s, %s,\n' % (cfloat(x), cfloat(y)))
    w('};\n\n')
    # the bitmaps, embedded
    for i, name in enumerate(g.images):
        data = open(os.path.join(root, 'Resources', name), 'rb').read()
        w('static const unsigned char kImg%d[] = {  // %s\n' % (i, name))
        for o in range(0, len(data), 24):
            w('    ' + ', '.join('0x%02x' % b for b in data[o:o + 24]) + ',\n')
        w('};\n')
    w('\nstatic const ImageFile kImages[] = {\n')
    for i, name in enumerate(g.images):
        w('    { "%s", kImg%d, sizeof(kImg%d) },\n' % (name, i, i))
    if not g.images:
        w('    { "", nullptr, 0 },\n')
    w('};\n\nstatic const ThemeData kThemes[] = {\n')
    order = ['bar', 'tray', 'btn', 'btnHot', 'btnDown', 'act', 'actHot', 'flash', 'start', 'startHot', 'startDown',
             'toggle', 'toggleHot', 'toggleDown']
    for t in themes:
        sh = lambda s: '{ 0x%08xu, %s, %s }' % (s[0], cfloat(s[1]), cfloat(s[2]))
        w('    { "%s", "%s",\n' % (t['name'], t['family']))
        w('      { %s },\n' % ', '.join(str(t['roots'][p]) for p in order))
        w('      "%s", %s, %s, %s, %s, %s, %d,\n' % (t['font'], cfloat(t['fontPx']), cfloat(t['barH']), q(t['btnMargin']),
                                               cfloat(t['taskW']), cfloat(t['taskMinW']), t['floating']))
        w('      %d,\n' % t['floatImg'])
        w('      0x%08xu, 0x%08xu, 0x%08xu, 0x%08xu, 0x%08xu, %d,\n' % (
            t['fg'], t['fgHot'], t['fgDown'], t['fgAct'], t['fgFlash'], t['actBold']))
        w('      0x%08xu, %s, %s, %s,\n' % (t['clockFg'], q(t['clockMargin']), sh(t['clockShadow']), q(t['trayMargin'])))
        w('      %s, %s, %s, %s, 0x%08xu,\n' % (cfloat(t['startW']), cfloat(t['startH']), q(t['startMargin']),
                                               q(t['startPad']), t['itemFg']))
        w('      "%s", "%s", %s, %d, %d, %s, %s, %d,\n' % (
            t['label'], t['labelFont'], cfloat(t['labelPx']), t['labelItalic'], t['labelBold'], q(t['labelMargin']),
            sh(t['labelShadow']), t['labelShown']))
        w('      %d, %s, %s, %s, 0x%08xu, %s, 0x%08xu, 0x%08xu, %d,\n' % (
            t['icon'], q(t['iconMargin']), cfloat(t['iconW']), cfloat(t['iconH']), t['toggleFg'], q(t['toggleMargin']),
            t['tipBg'], t['tipFg'], t['transparent']))
        w('      { ' + ', '.join('0x%08xu' % t[k] for k in ('ButtonFace', 'ButtonHighlight', 'ButtonLight', 'ButtonShadow',
                                                          'ButtonDarkShadow', 'ButtonFlashingFace', 'ButtonForeground',
                                                          'InputLanguageBackground')) + ' } },\n')
    w('};\n')


if __name__ == '__main__':
    main()
