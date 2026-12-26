// Buttons for playback, with pictures that the script draws itself, and a menu for the order.
'use strict';
window.DefineScript('Buttons', { author: 'luvar1000', version: '1' });
include('Flags.js');
include('Helpers.js');

const size = 34, gap = 6;
const shapes = { // on a square of 16
    stop: [[[4, 4], [12, 4], [12, 12], [4, 12]]],
    play: [[[5, 3], [13, 8], [5, 13]]],
    pause: [[[4, 3], [7, 3], [7, 13], [4, 13]], [[9, 3], [12, 3], [12, 13], [9, 13]]],
    previous: [[[12, 3], [12, 13], [5, 8]], [[3, 3], [5, 3], [5, 13], [3, 13]]],
    next: [[[4, 3], [11, 8], [4, 13]], [[11, 3], [13, 3], [13, 13], [11, 13]]],
    order: [[[2, 4], [14, 4], [14, 6], [2, 6]], [[2, 7], [14, 7], [14, 9], [2, 9]], [[2, 10], [14, 10], [14, 12], [2, 12]]],
};
const orders = ['Default', 'Repeat (playlist)', 'Repeat (track)', 'Random', 'Shuffle (tracks)', 'Shuffle (albums)', 'Shuffle (folders)'];
let over = -1, pressed = -1;

function chooseOrder(x, y) {
    const menu = window.CreatePopupMenu();
    orders.forEach((name, i) => menu.AppendMenuItem(MF_STRING, i + 1, name));
    menu.CheckMenuRadioItem(1, orders.length, plman.PlaybackOrder + 1);
    const id = menu.TrackPopupMenu(x, y);
    if (id) plman.PlaybackOrder = id - 1;
}
const buttons = [
    { shape: () => 'stop', hint: () => 'Stop', run: () => fb.Stop() },
    { shape: () => fb.IsPlaying && !fb.IsPaused ? 'pause' : 'play', hint: () => fb.IsPlaying && !fb.IsPaused ? 'Pause' : 'Play', run: () => fb.PlayOrPause() },
    { shape: () => 'previous', hint: () => 'Previous', run: () => fb.Prev() },
    { shape: () => 'next', hint: () => 'Next', run: () => fb.Next() },
    { shape: () => 'order', hint: () => `Order: ${orders[plman.PlaybackOrder]}`, run: i => chooseOrder(left(i), top() + size) },
];

function left(i) { return Math.round((window.Width - buttons.length * (size + gap) + gap) / 2) + i * (size + gap); }
function top() { return Math.round((window.Height - size) / 2); }
function find(x, y) { return y < top() || y >= top() + size ? -1 : buttons.findIndex((button, i) => x >= left(i) && x < left(i) + size); }

// Each picture is drawn once
const pictures = new Map();
function picture(name, colour) {
    const key = `${name} ${colour}`;
    if (!pictures.has(key)) {
        const image = gdi.CreateImage(64, 64), gr = image.GetGraphics();
        gr.SetSmoothingMode(SmoothingMode.AntiAlias);
        for (const shape of shapes[name]) gr.FillPolygon(colour, 0, shape.map(([x, y]) => [x * 4, y * 4]));
        image.ReleaseGraphics(gr);
        pictures.set(key, image);
    }
    return pictures.get(key);
}

function on_paint(gr) {
    const back = window.GetColourDUI(1), text = window.GetColourDUI(0), mark = window.GetColourDUI(3);
    gr.FillSolidRect(0, 0, window.Width, window.Height, back);
    gr.SetSmoothingMode(SmoothingMode.AntiAlias);
    buttons.forEach((button, i) => {
        if (i === over) gr.FillRoundRect(left(i), top(), size, size, 6, 6, setAlpha(mark, i === pressed ? 160 : 70));
        gr.DrawImage(picture(button.shape(), text), left(i) + 5, top() + 5, size - 10, size - 10, 0, 0, 64, 64);
    });
}

function hover(i) {
    if (i === over) return;
    over = i;
    window.SetCursor(i < 0 ? IDC_ARROW : IDC_HAND);
    if (i < 0) window.Tooltip.Deactivate();
    else {
        window.Tooltip.Text = buttons[i].hint();
        window.Tooltip.Activate();
    }
    window.Repaint();
}
function on_mouse_move(x, y) { hover(find(x, y)); }
function on_mouse_leave() { pressed = -1; hover(-1); }
function on_mouse_lbtn_down(x, y) { pressed = find(x, y); window.Repaint(); }
function on_mouse_lbtn_dblclk(x, y) { on_mouse_lbtn_down(x, y); } // quick clicks count, too
function on_mouse_lbtn_up(x, y) {
    const i = find(x, y), was = pressed;
    pressed = -1;
    window.Repaint();
    if (i >= 0 && i === was) buttons[i].run(i);
}
function on_playback_new_track() { window.Repaint(); }
function on_playback_pause() { window.Repaint(); }
function on_playback_stop() { window.Repaint(); }
function on_colours_changed() { pictures.clear(); window.Repaint(); }
