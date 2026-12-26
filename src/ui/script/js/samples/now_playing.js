// What plays, with its cover. The mouse wheel changes the size of the text, and a click on the cover hides it.
'use strict';
window.DefineScript('Now playing', { author: 'luvar1000', version: '1' });
include('Flags.js');
include('Helpers.js');

const lines = ['[%title%]', '[%artist%]', "[%album%][ '('%date%')']", '[%codec%][ | %bitrate% kbps][ | %samplerate% Hz]'].map(text => fb.TitleFormat(text));
let size = window.GetProperty('Text size', 16);
let showCover = window.GetProperty('Show the cover', true);
let cover = null, wanted = 0;
let fonts, colours, texts = [];

function setUp() {
    const name = window.GetFontDUI(0).Name;
    fonts = [gdi.Font(name, Math.round(size * 1.4), 1), gdi.Font(name, size), gdi.Font(name, size), gdi.Font(name, Math.max(8, Math.round(size * 0.8)))];
    const text = window.GetColourDUI(0), back = window.GetColourDUI(1);
    colours = { back, edge: blendColours(back, window.GetColourDUI(3), 0.25), lines: [text, text, blendColours(text, back, 0.25), blendColours(text, back, 0.5)] };
}

function track() { return fb.GetNowPlaying() || fb.GetFocusItem(); }

function update() {
    const now = track();
    texts = now ? lines.map(format => format.EvalWithMetadb(now)) : ['Nothing is selected'];
    window.Repaint();
}

async function loadCover() {
    const now = track(), mine = ++wanted;
    const { image } = now && showCover ? await utils.GetAlbumArtAsyncV2(0, now) : { image: null };
    if (mine !== wanted) return; // another track has begun meanwhile
    cover = image;
    window.Repaint();
}

function side() { return showCover && cover ? Math.max(1, Math.min(window.Height - 20, Math.floor(window.Width / 2) - 20)) : 0; }

function on_paint(gr) {
    const w = window.Width, h = window.Height;
    gr.FillGradRect(0, 0, w, h, 90, colours.back, colours.edge);
    let left = 14;
    if (side()) {
        const part = side() / Math.max(cover.Width, cover.Height), cw = Math.round(cover.Width * part), ch = Math.round(cover.Height * part);
        gr.DrawImage(cover, 10, Math.round((h - ch) / 2), cw, ch, 0, 0, cover.Width, cover.Height);
        left = 10 + cw + 14;
    }
    const heights = texts.map((text, i) => text ? gr.CalcTextHeight(text, fonts[i]) + 2 : 0);
    let y = Math.max(4, Math.round((h - heights.reduce((a, b) => a + b, 0)) / 2));
    texts.forEach((text, i) => {
        gr.GdiDrawText(text, fonts[i], colours.lines[i], left, y, w - left - 8, heights[i], DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += heights[i];
    });
}

function on_mouse_wheel(step) {
    size = Math.min(60, Math.max(8, size + step));
    window.SetProperty('Text size', size);
    setUp();
    window.Repaint();
}
function on_mouse_lbtn_up(x) {
    if (showCover && !(side() && x < side() + 10)) return;
    showCover = !showCover;
    window.SetProperty('Show the cover', showCover);
    loadCover();
}
function on_playback_new_track() { update(); loadCover(); }
function on_playback_stop() { update(); loadCover(); }
function on_playback_dynamic_info_track() { update(); }
function on_item_focus_change() { if (!fb.IsPlaying) { update(); loadCover(); } }
function on_metadb_changed() { update(); }
function on_colours_changed() { setUp(); window.Repaint(); }
function on_font_changed() { setUp(); window.Repaint(); }

setUp();
update();
loadCover();
