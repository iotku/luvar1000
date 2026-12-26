// Where the track is. Click or drag to go somewhere else; the right button calls a drag off.
'use strict';
window.DefineScript('Seekbar', { author: 'luvar1000', version: '1' });
include('Flags.js');
include('Helpers.js');

const font = window.GetFontDUI(0);
const elapsed = fb.TitleFormat('%playback_time%'), whole = fb.TitleFormat('%length%');
const edge = 56;
let dragged = -1; // where to, from 0 to 1; -1: no drag
let hint = false;

const room = () => Math.max(1, window.Width - 2 * edge);
const place = x => Math.min(1, Math.max(0, (x - edge) / room()));
const time = seconds => utils.FormatDuration(seconds);

function on_paint(gr) {
    const w = window.Width, h = window.Height, back = window.GetColourDUI(1), text = window.GetColourDUI(0), mark = window.GetColourDUI(3);
    gr.FillSolidRect(0, 0, w, h, back);
    const y = Math.round(h / 2) - 3;
    gr.SetSmoothingMode(SmoothingMode.AntiAlias);
    gr.FillRoundRect(edge, y, room(), 6, 3, 3, blendColours(back, text, 0.2));
    const length = fb.PlaybackLength;
    if (fb.IsPlaying && length > 0) {
        const at = dragged >= 0 ? dragged : Math.min(1, fb.PlaybackTime / length);
        gr.FillRoundRect(edge, y, Math.max(6, Math.round(room() * at)), 6, 3, 3, mark);
        gr.FillEllipse(edge + room() * at - 7, y - 4, 14, 14, mark);
        const format = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        gr.GdiDrawText(dragged >= 0 ? time(dragged * length) : elapsed.Eval(), font, text, 0, 0, edge - 8, h, format | DT_RIGHT);
        gr.GdiDrawText(whole.Eval(), font, text, w - edge + 8, 0, edge - 8, h, format);
    }
}

function on_mouse_lbtn_down(x) {
    if (!fb.IsPlaying || fb.PlaybackLength <= 0) return;
    dragged = place(x);
    window.Repaint();
}
function on_mouse_move(x) {
    if (dragged < 0) return;
    dragged = place(x);
    window.Tooltip.Text = time(dragged * fb.PlaybackLength);
    if (!hint) window.Tooltip.Activate();
    hint = true;
    window.Repaint();
}
function let_go() {
    dragged = -1;
    hint = false;
    window.Tooltip.Deactivate();
    window.Repaint();
}
function on_mouse_lbtn_up() {
    if (dragged < 0) return;
    fb.PlaybackTime = dragged * fb.PlaybackLength;
    let_go();
}
function on_mouse_rbtn_up() {
    if (dragged < 0) return false;
    let_go();
    return true; // no menu
}
function on_mouse_wheel(step) { if (fb.IsPlaying) fb.PlaybackTime = Math.max(0, fb.PlaybackTime + 5 * step); }
function on_playback_time() { window.Repaint(); }
function on_playback_seek() { window.Repaint(); }
function on_playback_pause() { window.Repaint(); }
function on_playback_new_track() { let_go(); }
function on_playback_stop() { let_go(); }
function on_colours_changed() { window.Repaint(); }
