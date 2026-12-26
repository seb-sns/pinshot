#!/usr/bin/python3
"""Pinshot captures a region on Hyprland, adds numbered labels and copies a PNG."""

from functools import lru_cache
import json
import math
import subprocess
import sys

import cairo
import gi

gi.require_version("GdkPixbuf", "2.0")
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GtkLayerShell", "0.1")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, GtkLayerShell as Layer  # noqa: E402


def capture():
    monitors = json.loads(subprocess.check_output(["hyprctl", "-j", "monitors"]))
    output = next((m for m in monitors if m["focused"]), None)
    if not output:
        raise RuntimeError("No focused display.")
    # grim can wait indefinitely for a frame from a sleeping output.
    if output.get("dpmsStatus") is False:
        raise RuntimeError("Wake the focused display before capturing.")
    display = Gdk.Display.get_default()
    for i in range(display.get_n_monitors()):
        monitor = display.get_monitor(i)
        rect = monitor.get_geometry()
        if (rect.x, rect.y) == (output["x"], output["y"]):
            # Stream raw pixels. Only the final clipboard image needs PNG compression.
            process = Gio.Subprocess.new(
                ["grim", "-t", "ppm", "-o", output["name"], "-"],
                Gio.SubprocessFlags.STDOUT_PIPE,
            )
            pixels = GdkPixbuf.Pixbuf.new_from_stream(process.get_stdout_pipe())
            process.wait_check()
            return monitor, Gdk.cairo_surface_create_from_pixbuf(pixels, 1, None)
    raise RuntimeError("Could not locate the focused display.")


def crop(source, x, y, width, height):
    result = cairo.ImageSurface(cairo.FORMAT_RGB24, width, height)
    ctx = cairo.Context(result)
    ctx.set_source_surface(source, -x, -y)
    ctx.paint()
    return result


@lru_cache(maxsize=128)
def numeral(number):
    # Measure the visible outline once, independent of hinting and preview zoom.
    ctx = cairo.Context(cairo.RecordingSurface(cairo.CONTENT_ALPHA, None))
    options = cairo.FontOptions()
    options.set_hint_style(cairo.HINT_STYLE_NONE)
    options.set_hint_metrics(cairo.HINT_METRICS_OFF)
    ctx.set_font_options(options)
    ctx.select_font_face(
        "Liberation Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD
    )
    ctx.set_font_size(64)
    ctx.text_path(str(number))
    left, top, right, bottom = ctx.path_extents()
    scale = min((13 if number < 10 else 12) / (bottom - top), 21 / (right - left))
    return ctx.copy_path(), scale, (left + right) / 2, (top + bottom) / 2


def badge(ctx, x, y, radius, number):
    ctx.save()
    ctx.translate(x, y)
    ctx.scale(radius / 17, radius / 17)
    # A pale rim and a dark keyline keep the label distinct on either background.
    for r, color in (
        (17, (0.92, 0.98, 0.96)),
        (16, (0.09, 0.21, 0.23)),
        (14, (0.61, 0.85, 0.80)),
    ):
        ctx.arc(0, 0, r, 0, math.tau)
        ctx.set_source_rgb(*color)
        ctx.fill()
    path, scale, cx, cy = numeral(number)
    ctx.scale(scale, scale)
    ctx.translate(-cx, -cy)
    ctx.append_path(path)
    ctx.set_source_rgb(0.06, 0.16, 0.18)
    ctx.fill()
    ctx.restore()


class Shot:
    def __init__(self, image):
        self.image = image
        self.width = image.get_width()
        self.height = image.get_height()
        self.radius = min(self.width / 2, self.height / 2, max(17, self.width / 100))
        self.points = []

    def position(self, x, y):
        r = self.radius
        return max(r, min(x, self.width - r)), max(r, min(y, self.height - r))

    def pick(self, x, y):
        for i in reversed(range(len(self.points))):
            if math.dist(self.points[i], (x, y)) <= self.radius:
                return i
        self.points.append(self.position(x, y))
        return len(self.points) - 1

    def draw(self, ctx):
        ctx.set_source_surface(self.image)
        ctx.get_source().set_extend(cairo.EXTEND_PAD)
        ctx.rectangle(0, 0, self.width, self.height)
        ctx.fill()
        left, top, right, bottom = ctx.clip_extents()
        r = self.radius
        for n, (x, y) in enumerate(self.points, 1):
            if left - r < x < right + r and top - r < y < bottom + r:
                badge(ctx, x, y, r, n)

    def png(self):
        result = self.image
        if self.points:
            result = cairo.ImageSurface(cairo.FORMAT_RGB24, self.width, self.height)
            self.draw(cairo.Context(result))
        pixels = Gdk.pixbuf_get_from_surface(result, 0, 0, self.width, self.height)
        # The pixbuf owns its pixels. Release the annotated surface before encoding.
        del result
        return pixels.save_to_bufferv("png", ["compression"], ["1"])[1]


CSS = b"""
#panel {
    background: #26343b; color: #e1eceb; border-radius: 16px;
    border: 1px solid #41555c; padding: 8px;
    box-shadow: 0 5px 16px rgba(0,0,0,.25);
}
#panel label { font: 600 14px "Adwaita Sans", sans-serif; color: inherit; }
#panel button {
    background: transparent; color: #e1eceb; border: none; box-shadow: none;
    text-shadow: none; border-radius: 9px; min-width: 36px; min-height: 36px;
    padding: 0; -gtk-icon-shadow: none;
}
#panel button:hover { background: #364950; }
#panel button:disabled { color: #80969b; }
#panel button#copy { background: #9cd9cc; color: #142f37; padding: 0 16px; }
#panel button#copy:hover { background: #b4e8d9; }
#panel separator { background: #45595e; margin: 6px; min-width: 1px; }
"""


def panel(align):
    box = Gtk.Box(spacing=6, name="panel", halign=Gtk.Align.CENTER, valign=align)
    box.set_margin_top(22)
    box.set_margin_bottom(22)
    return box


def button(icon, tooltip, action):
    widget = Gtk.Button.new_from_icon_name(icon, Gtk.IconSize.BUTTON)
    widget.set_tooltip_text(tooltip)
    widget.connect("clicked", lambda *_: action())
    return widget


class Editor(Gtk.Window):
    def __init__(self, image):
        super().__init__(title="Pinshot", decorated=False)
        self.screen_image = image
        self.shot = None
        self.start = self.end = None
        self.drag = None
        self.connect("destroy", lambda *_: Gtk.main_quit())
        self.connect("key-press-event", self.key)

        css = Gtk.CssProvider()
        css.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(
            self.get_screen(), css, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
        )
        overlay = Gtk.Overlay()
        self.add(overlay)
        self.canvas = Gtk.DrawingArea()
        overlay.add(self.canvas)
        self.canvas.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
            | Gdk.EventMask.BUTTON1_MOTION_MASK
        )
        self.canvas.connect("realize", lambda *_: self.cursor("crosshair"))
        self.canvas.connect("draw", self.draw_canvas)
        self.canvas.connect("button-press-event", self.press)
        self.canvas.connect("motion-notify-event", self.move)
        self.canvas.connect("button-release-event", self.release)

        self.hint = panel(Gtk.Align.START)
        self.hint.add(
            Gtk.Label(
                label="  Drag to capture     ·     Enter for full screen     ·     Esc to cancel  ",
                margin=5,
            )
        )
        overlay.add_overlay(self.hint)
        overlay.set_overlay_pass_through(self.hint, True)

        self.bar = panel(Gtk.Align.END)
        self.bar.set_no_show_all(True)
        self.next_number = Gtk.DrawingArea(width_request=32, height_request=36)
        self.next_number.connect("draw", self.draw_next)
        self.bar.add(self.next_number)
        self.label = Gtk.Label(label="Click to number", margin_end=6)
        self.bar.add(self.label)
        self.bar.add(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))
        self.undo_button = button(
            "edit-undo-symbolic", "Undo (Ctrl+Z or right-click)", self.undo
        )
        self.undo_button.set_sensitive(False)
        self.bar.add(self.undo_button)
        copy = Gtk.Button(
            label="Copy  ↵", name="copy", tooltip_text="Copy and close (Enter)"
        )
        copy.connect("clicked", lambda *_: self.copy())
        self.bar.add(copy)
        self.bar.add(button("window-close-symbolic", "Cancel (Esc)", self.destroy))
        overlay.add_overlay(self.bar)

    def cursor(self, name):
        self.canvas.get_window().set_cursor(
            Gdk.Cursor.new_from_name(self.get_display(), name)
        )

    def view(self):
        w, h = self.canvas.get_allocated_width(), self.canvas.get_allocated_height()
        if not self.shot:
            return (
                0,
                0,
                w / self.screen_image.get_width(),
                h / self.screen_image.get_height(),
            )
        h -= 96
        scale = min((w - 48) / self.shot.width, (h - 48) / self.shot.height, 1)
        return (
            round((w - scale * self.shot.width) / 2),
            round((h - scale * self.shot.height) / 2),
            scale,
            scale,
        )

    def coords(self, event):
        x, y, sx, sy = self.view()
        return (event.x - x) / sx, (event.y - y) / sy

    def selection(self):
        x1, y1 = self.start
        x2, y2 = self.end
        left, top = max(0, round(min(x1, x2))), max(0, round(min(y1, y2)))
        right = min(self.screen_image.get_width(), round(max(x1, x2)))
        bottom = min(self.screen_image.get_height(), round(max(y1, y2)))
        return left, top, right - left, bottom - top

    def draw_next(self, widget, ctx):
        if self.shot:
            badge(
                ctx,
                widget.get_allocated_width() / 2,
                widget.get_allocated_height() / 2,
                13,
                len(self.shot.points) + 1,
            )

    def draw_canvas(self, widget, ctx):
        x, y, sx, sy = self.view()
        if self.shot:
            ctx.set_source_rgb(0.09, 0.13, 0.16)
            ctx.paint()
            ctx.translate(x, y)
            ctx.scale(sx, sy)
            self.shot.draw(ctx)
            return

        ctx.scale(sx, sy)
        ctx.set_source_surface(self.screen_image)
        ctx.paint()
        ctx.set_source_rgba(0.06, 0.11, 0.13, 0.46)
        ctx.paint()
        if self.start:
            ctx.rectangle(*self.selection())
            ctx.set_source_surface(self.screen_image)
            ctx.fill_preserve()
            ctx.set_source_rgb(0.61, 0.85, 0.80)
            ctx.set_line_width(2 / sx)
            ctx.stroke()

    def edit(self, image):
        self.shot = Shot(image)
        self.screen_image = None
        self.start = self.end = None
        self.hint.hide()
        self.bar.set_no_show_all(False)
        self.bar.show_all()
        self.canvas.queue_draw()

    def press(self, widget, event):
        if event.type != Gdk.EventType.BUTTON_PRESS:
            return
        if event.button == 3:
            if self.shot:
                self.undo()
            else:
                self.destroy()
            return
        if event.button != 1:
            return
        x, y = self.coords(event)
        if not self.shot:
            self.start = self.end = (x, y)
            self.hint.hide()
        elif 0 <= x < self.shot.width and 0 <= y < self.shot.height:
            count = len(self.shot.points)
            index = self.shot.pick(x, y)
            cx, cy = self.shot.points[index]
            self.drag = index, cx - x, cy - y
            self.cursor("grabbing")
            if index == count:
                self.changed((cx, cy))

    def redraw_badge(self, point):
        left, top, scale, _ = self.view()
        x, y = point
        r = self.shot.radius * scale + 2
        size = math.ceil(2 * r) + 1
        self.canvas.queue_draw_area(
            math.floor(left + x * scale - r),
            math.floor(top + y * scale - r),
            size,
            size,
        )

    def move(self, widget, event):
        if self.start:
            # Only the strips swept by the two moving edges have changed.
            _, _, sx, sy = self.view()
            ax, ay = self.start
            ox, oy = self.end
            self.end = self.coords(event)
            x, y = self.end
            for x1, y1, x2, y2 in ((ox, ay, x, oy), (ax, oy, x, y)):
                self.canvas.queue_draw_area(
                    math.floor(min(x1, x2) * sx) - 3,
                    math.floor(min(y1, y2) * sy) - 3,
                    math.ceil(abs(x2 - x1) * sx) + 7,
                    math.ceil(abs(y2 - y1) * sy) + 7,
                )
        elif self.drag is not None:
            index, dx, dy = self.drag
            x, y = self.coords(event)
            point = self.shot.position(x + dx, y + dy)
            if point != self.shot.points[index]:
                self.redraw_badge(self.shot.points[index])
                self.shot.points[index] = point
                self.redraw_badge(point)

    def release(self, widget, event):
        if event.button != 1:
            return
        if self.start:
            self.end = self.coords(event)
            rect = self.selection()
            if min(rect[2:]) >= 8:
                self.edit(crop(self.screen_image, *rect))
            else:
                self.start = self.end = None
                self.hint.show()
                self.canvas.queue_draw()
        elif self.drag is not None:
            self.move(widget, event)
        self.drag = None
        self.cursor("crosshair")

    def changed(self, point):
        self.undo_button.set_sensitive(bool(self.shot.points))
        self.next_number.queue_draw()
        self.redraw_badge(point)

    def undo(self):
        if self.shot.points:
            self.drag = None
            self.changed(self.shot.points.pop())

    def copy(self):
        try:
            subprocess.run(
                ["wl-copy", "--type", "image/png"], input=self.shot.png(), check=True
            )
        except (OSError, subprocess.CalledProcessError, GLib.Error, cairo.Error):
            self.label.set_text("Copy failed. Try again")
            return
        self.destroy()

    def key(self, widget, event):
        key = event.keyval
        ctrl = event.state & Gdk.ModifierType.CONTROL_MASK
        if key == Gdk.KEY_Escape:
            self.destroy()
        elif key in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            if self.shot:
                self.copy()
            else:
                self.edit(self.screen_image)
        elif self.shot and ctrl and key == Gdk.KEY_c:
            self.copy()
        elif self.shot and ctrl and key == Gdk.KEY_z:
            self.undo()
        else:
            return False
        return True


def main():
    if not Layer.is_supported():
        raise RuntimeError("Pinshot requires a Wayland compositor with layer shell.")
    monitor, image = capture()
    window = Editor(image)
    # Let the editor release the monitor-sized capture when a crop replaces it.
    del image
    Layer.init_for_window(window)
    Layer.set_namespace(window, "pinshot")
    Layer.set_monitor(window, monitor)
    Layer.set_layer(window, Layer.Layer.OVERLAY)
    Layer.set_exclusive_zone(window, -1)
    Layer.set_keyboard_mode(window, Layer.KeyboardMode.EXCLUSIVE)
    for edge in (Layer.Edge.TOP, Layer.Edge.BOTTOM, Layer.Edge.LEFT, Layer.Edge.RIGHT):
        Layer.set_anchor(window, edge, True)
    window.show_all()
    Gtk.main()


if __name__ == "__main__":
    try:
        main()
    except (
        OSError,
        subprocess.CalledProcessError,
        RuntimeError,
        cairo.Error,
        GLib.Error,
    ) as error:
        print(error, file=sys.stderr)
        subprocess.run(["notify-send", "Pinshot", "Could not capture the screen."])
        sys.exit(1)
