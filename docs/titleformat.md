# Title formatting

Used for columns, titles, sorting and file names. It follows the language foobar2000 users know, and
is written from its public documentation and behaviour, not from its code.

| Syntax | Meaning |
|---|---|
| `%field%` | A field; `?` if the track lacks it |
| `$name(a,b)` | A function |
| `[...]` | Shown only if a field inside exists |
| `'text'` | Taken literally; `''` is one quotation mark |
| `//` at the start of a line | Comment |

Line breaks are ignored. Mistakes show in the output: `[SYNTAX ERROR IN FORMATTING STRING]`,
`[UNKNOWN FUNCTION]` or `[INVALID $NAME SYNTAX]`.

Everything also counts as true or false, which `[...]`, `$if` and the like use. A field is true if it
exists, plain text is false, joined parts are true if any of them is.

## Fields

Any tag works by its name. Several values are joined with `, `. These have more to them:

- `%artist%`, `%album artist%`: use each other, then composer and performer
- `%track artist%`: the artist, only if different from the album artist
- `%title%`: the file name if there is no title
- `%tracknumber%` has two digits or more, `%track number%` as few as possible. `%totaltracks%`,
  `%discnumber%` and `%totaldiscs%` also understand `3/12`
- `%codec%`, `%bitrate%`, `%samplerate%`, `%channels%`, and `%__name%` for anything else about the audio
- `%length%`, `%length_ex%`, `%length_seconds%`, `%length_seconds_fp%`, `%length_samples%`
- `%filename%`, `%filename_ext%`, `%directoryname%`, `%path%`, `%subsong%`, `%filesize%`,
  `%filesize_natural%`, `%last_modified%`, `%added%`
- `%play_count%` (0 if never), `%first_played%`, `%last_played%`, `%rating%` (1 to 5) and `%rating_stars%`, see [interface.md](interface.md#playback-statistics).
  Without a rating given in the player, `%rating%` is the file's tag of that name

## Functions

- Numbers: `add sub mul div mod max min muldiv rand`
- Logic: `and or not xor greater longer strcmp stricmp`
- Choices: `if if2 if3 ifequal ifgreater iflonger select`
- Text: `abbr ascii caps caps2 char crc32 crlf cut fix_eol hex insert left len len2 longest lower num
  pad pad_right padcut padcut_right progress progress2 repeat replace right roman rot13 shortest
  strchr strrchr strstr stripprefix substr swapprefix tab trim upper`
- Colours: `rgb hsl blend transition`, see below
- Paths: `directory directory_path ext filename`
- Dates: `date day_of_month month time year`
- Tags as they are: `meta meta_sep meta_num meta_test info`
- Variables: `put puts get`

Characters are Unicode ones, not bytes.

## Colours

These work in the columns of the playlist. Everywhere else, such as in the window title, when sorting and in the names of
files, they give nothing, so a pattern can be used there as it is.

- `$rgb(r,g,b)` gives the text that follows a colour, each part from 0 to 255; `$rgb()` goes back to the usual one.
  `$rgb(r,g,b,r,g,b)` has a second colour for selected rows. Without that, they have the usual colour of selected text.
- `$hsl(h,s,l)` is the same with hue, saturation and lightness, each from 0 to 240
- `$blend(colour1,colour2,part,total)` is a colour between two others: `$blend($rgb(0,128,0),$rgb(255,0,0),%bitrate%,320)`
- `$transition(text,colour1,colour2)` goes from one colour to the other within a text

## Not yet compared with the original

The documentation leaves these open, so we chose:

- dividing by zero gives 0
- arithmetic and text functions are true if an argument is
- `$num(-7,3)` gives `-07`, counting the sign
- `$caps` starts a new word after anything but letters, digits and apostrophes
- `$substr(s,from,to)` includes both ends
- `$abbr` drops round brackets and keeps square ones, as in the documented example
- colours in the text given to `$transition` stay as they are, and the last colour goes on after it

`%playback_time%`, `%list_index%` and similar fields come with the parts of the player that know them.
