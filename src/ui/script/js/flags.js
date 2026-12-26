// The numbers of Windows that scripts use by these names. Loaded by include() where a script asks for Flags.js without
// bringing one.
const DT_TOP = 0x0, DT_LEFT = 0x0, DT_CENTER = 0x1, DT_RIGHT = 0x2, DT_VCENTER = 0x4, DT_BOTTOM = 0x8, DT_WORDBREAK = 0x10, DT_SINGLELINE = 0x20,
    DT_EXPANDTABS = 0x40, DT_NOCLIP = 0x100, DT_CALCRECT = 0x400, DT_NOPREFIX = 0x800, DT_PATH_ELLIPSIS = 0x4000, DT_END_ELLIPSIS = 0x8000,
    DT_MODIFYSTRING = 0x10000, DT_RTLREADING = 0x20000, DT_WORD_ELLIPSIS = 0x40000, DT_HIDEPREFIX = 0x100000;
const StringFormatFlags = { DirectionRightToLeft: 0x1, DirectionVertical: 0x2, NoWrap: 0x1000, LineLimit: 0x2000, NoClip: 0x4000 };
const StringAlignment = { Near: 0, Centre: 1, Far: 2 };
const StringTrimming = { None: 0, Character: 1, Word: 2, EllipsisCharacter: 3, EllipsisWord: 4, EllipsisPath: 5 };
const FontStyle = { Regular: 0, Bold: 1, Italic: 2, BoldItalic: 3, Underline: 4, Strikeout: 8 };
const SmoothingMode = { Invalid: -1, Default: 0, HighSpeed: 1, HighQuality: 2, None: 3, AntiAlias: 4 };
const InterpolationMode = { Invalid: -1, Default: 0, LowQuality: 1, HighQuality: 2, Bilinear: 3, Bicubic: 4, NearestNeighbor: 5, HighQualityBilinear: 6, HighQualityBicubic: 7 };
const TextRenderingHint = { SystemDefault: 0, SingleBitPerPixelGridFit: 1, SingleBitPerPixel: 2, AntiAliasGridFit: 3, AntiAlias: 4, ClearTypeGridFit: 5 };
const RotateFlipType = { RotateNoneFlipNone: 0, Rotate90FlipNone: 1, Rotate180FlipNone: 2, Rotate270FlipNone: 3, RotateNoneFlipX: 4, Rotate90FlipX: 5, RotateNoneFlipY: 6, Rotate90FlipY: 7 };
const MF_STRING = 0x0, MF_GRAYED = 0x1, MF_DISABLED = 0x2, MF_CHECKED = 0x8, MF_POPUP = 0x10, MF_SEPARATOR = 0x800;
const MK_LBUTTON = 0x1, MK_RBUTTON = 0x2, MK_SHIFT = 0x4, MK_CONTROL = 0x8, MK_MBUTTON = 0x10;
const VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0d, VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_ALT = 0x12, VK_ESCAPE = 0x1b, VK_SPACE = 0x20, VK_PGUP = 0x21, VK_PGDN = 0x22,
    VK_END = 0x23, VK_HOME = 0x24, VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_INSERT = 0x2d, VK_DELETE = 0x2e, VK_F1 = 0x70, VK_F5 = 0x74, VK_F12 = 0x7b;
const IDC_ARROW = 32512, IDC_IBEAM = 32513, IDC_WAIT = 32514, IDC_CROSS = 32515, IDC_SIZENWSE = 32642, IDC_SIZENESW = 32643, IDC_SIZEWE = 32644, IDC_SIZENS = 32645,
    IDC_SIZEALL = 32646, IDC_NO = 32648, IDC_HAND = 32649, IDC_HELP = 32651;
const DLGC_WANTARROWS = 0x1, DLGC_WANTTAB = 0x2, DLGC_WANTALLKEYS = 0x4, DLGC_WANTCHARS = 0x80;
const AlbumArtId = { front: 0, back: 1, disc: 2, icon: 3, artist: 4 };
const ColourTypeDUI = { text: 0, background: 1, highlight: 2, selection: 3 };
const FontTypeDUI = { defaults: 0, tabs: 1, lists: 2, playlists: 3, statusbar: 4, console: 5 };
const ColourTypeCUI = { text: 0, selection_text: 1, inactive_selection_text: 2, background: 3, selection_background: 4, inactive_selection_background: 5, active_item_frame: 6 };
const FontTypeCUI = { items: 0, labels: 1 };
const PlaybackOrder = { Default: 0, RepeatPlaylist: 1, RepeatTrack: 2, Random: 3, ShuffleTracks: 4, ShuffleAlbums: 5, ShuffleFolders: 6 };
