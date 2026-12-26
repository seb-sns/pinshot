import io
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import cairo

from pinshot import Editor, Gdk, Shot, badge, capture, crop


def surface(width, height):
    return cairo.ImageSurface(cairo.FORMAT_RGB24, width, height)


class CaptureTests(unittest.TestCase):
    @patch("pinshot.subprocess.check_output")
    @patch("pinshot.Gdk.Display.get_default")
    def test_sleeping_display_stops_before_capture(self, display, monitors):
        monitors.return_value = b'[{"focused":true,"dpmsStatus":false}]'
        with self.assertRaisesRegex(RuntimeError, "Wake"):
            capture()
        display.assert_not_called()

    @patch("pinshot.subprocess.check_output")
    @patch("pinshot.Gdk.Display.get_default")
    def test_unknown_power_state_still_checks_monitors(self, display, monitors):
        monitors.return_value = b'[{"focused":true}]'
        display.return_value.get_n_monitors.return_value = 0
        with self.assertRaisesRegex(RuntimeError, "locate"):
            capture()
        display.assert_called_once()


class ShotTests(unittest.TestCase):
    def test_visible_digits_are_centered(self):
        for number in (1, 2, 4, 7, 10, 11, 24, 100):
            with self.subTest(number=number):
                image = surface(100, 100)
                badge(cairo.Context(image), 50, 50, 45, number)
                data = image.get_data()
                # Find dark ink inside the mint disk, excluding the rim.
                ink = [
                    (x, y)
                    for y in range(15, 85)
                    for x in range(15, 85)
                    if (x - 50) ** 2 + (y - 50) ** 2 < 35**2
                    and data[(y * 100 + x) * 4 + 1] < 120
                ]
                self.assertTrue(ink)
                for axis in zip(*ink):
                    self.assertAlmostEqual(
                        (min(axis) + max(axis) + 1) / 2, 50, delta=0.5
                    )

    def test_crop_preserves_pixels(self):
        source = surface(400, 300)
        ctx = cairo.Context(source)
        ctx.set_source_rgb(1, 1, 1)
        ctx.rectangle(50, 80, 200, 100)
        ctx.fill()
        result = crop(source, 50, 80, 200, 100)
        self.assertEqual((result.get_width(), result.get_height()), (200, 100))
        self.assertEqual(bytes(result.get_data()), b"\xff" * 200 * 100 * 4)

    def test_numbers_are_baked_into_png_only(self):
        original = surface(640, 100)
        shot = Shot(original)
        empty = shot.png()
        for n in range(12):
            shot.pick(25 + n * 50, 50)
        result = cairo.ImageSurface.create_from_png(io.BytesIO(shot.png()))
        for n in range(12):
            mark = crop(result, 10 + n * 50, 35, 30, 30)
            self.assertNotEqual(
                bytes(mark.get_data()), bytes(surface(30, 30).get_data())
            )
        shot.points.clear()
        self.assertEqual(shot.png(), empty)

    def test_edges_and_reselection(self):
        shot = Shot(surface(640, 480))
        shot.pick(0, 0)
        shot.pick(639, 479)
        self.assertEqual(shot.points, [(17, 17), (623, 463)])
        self.assertEqual(shot.pick(16, 16), 0)
        self.assertEqual(len(shot.points), 2)


@unittest.skipUnless(Gdk.Display.get_default(), "GTK display required")
class EditorTests(unittest.TestCase):
    def setUp(self):
        self.editor = Editor(surface(1200, 800))
        self.editor.canvas.get_allocated_width = lambda: 1200
        self.editor.canvas.get_allocated_height = lambda: 800
        self.editor.cursor = lambda name: None

    def drag(self, start, end, button=1):
        def event(x, y):
            return SimpleNamespace(
                x=x, y=y, button=button, type=Gdk.EventType.BUTTON_PRESS
            )

        self.editor.press(None, event(*start))
        self.editor.move(None, event(*end))
        self.editor.release(None, event(*end))

    def key(self, key, modifiers=0):
        self.editor.key(None, SimpleNamespace(keyval=key, state=modifiers))

    def test_partial_redraw_matches_full_frame(self):
        e = self.editor
        frame = surface(1200, 800)
        ctx = cairo.Context(frame)
        e.canvas.queue_draw_area = ctx.rectangle
        e.canvas.queue_draw = lambda: ctx.rectangle(0, 0, 1200, 800)

        def check_frame():
            ctx.save()
            ctx.clip()
            e.draw_canvas(e.canvas, ctx)
            ctx.restore()
            expected = surface(1200, 800)
            e.draw_canvas(e.canvas, cairo.Context(expected))
            # Cairo RGB24 stores one pixel per 32-bit word. Compare without copying.
            self.assertEqual(frame.get_data().cast("I"), expected.get_data().cast("I"))

        e.canvas.queue_draw()
        e.start = e.end = (600, 400)
        for x, y in [(900, 700), (890, 698), (200, 100), (200, 650)]:
            e.move(None, SimpleNamespace(x=x, y=y))
            check_frame()
        self.key(Gdk.KEY_Return)
        check_frame()
        self.drag((150, 150), (150, 150))
        check_frame()
        self.drag((150, 150), (500, 400))
        check_frame()
        e.undo()
        check_frame()

    @patch("pinshot.subprocess.run")
    @patch.object(Editor, "destroy")
    def test_drag_undo_and_copy(self, destroy, run):
        self.drag((20, 20), (20, 20))
        self.assertIsNone(self.editor.shot)
        self.drag((900, 500), (100, 100))
        x, y, *_ = self.editor.view()
        self.drag((x + 50, y + 50), (x + 50, y + 50))
        self.drag((x + 55, y + 55), (x + 105, y + 155))
        self.drag((x + 200, y + 200), (x + 200, y + 200))
        self.key(Gdk.KEY_z, Gdk.ModifierType.CONTROL_MASK)
        self.assertEqual(self.editor.shot.points, [(100, 150)])
        self.key(Gdk.KEY_Return)
        run.assert_called_once_with(
            ["wl-copy", "--type", "image/png"], input=self.editor.shot.png(), check=True
        )
        destroy.assert_called_once()
        image = cairo.ImageSurface.create_from_png(
            io.BytesIO(run.call_args.kwargs["input"])
        )
        self.assertEqual((image.get_width(), image.get_height()), (800, 400))

    @patch("pinshot.subprocess.run")
    @patch.object(Editor, "destroy")
    def test_full_screen_scaling_and_cancel(self, destroy, run):
        self.key(Gdk.KEY_Return)
        self.drag((600, 352), (600, 352))
        self.assertEqual(self.editor.shot.points, [(600, 400)])
        self.drag((600, 352), (600, 352), button=3)
        self.assertEqual(self.editor.shot.points, [])
        self.key(Gdk.KEY_Escape)
        destroy.assert_called_once()
        run.assert_not_called()
