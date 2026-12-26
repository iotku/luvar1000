// Small functions that scripts expect by these names. Loaded by include() where a script asks for Helpers.js without
// bringing one.
function RGB(r, g, b) { return 0xff000000 + r * 0x10000 + g * 0x100 + b; }
function RGBA(r, g, b, a) { return a * 0x1000000 + r * 0x10000 + g * 0x100 + b; }
function getAlpha(colour) { return (colour >>> 24) & 0xff; }
function getRed(colour) { return (colour >>> 16) & 0xff; }
function getGreen(colour) { return (colour >>> 8) & 0xff; }
function getBlue(colour) { return colour & 0xff; }
function toRGB(colour) { return [getRed(colour), getGreen(colour), getBlue(colour)]; }
function setAlpha(colour, alpha) { return RGBA(...toRGB(colour), alpha); }
function blendColours(a, b, part) { return RGB(...toRGB(a).map((from, i) => Math.round(from + part * (toRGB(b)[i] - from)))); }
function Luminance(colour) { const [r, g, b] = toRGB(colour); return (0.299 * r + 0.587 * g + 0.114 * b) / 255; }
function StringFormat(across = 0, down = 0, trimming = 0, flags = 0) { return ((across << 28) | (down << 24) | (trimming << 20) | flags) >>> 0; }
