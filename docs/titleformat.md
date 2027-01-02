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
- `%codec%` (the extension of the file if it is not known), `%codec_profile%`, `%codec_long%` (both), `%bitrate%`, `%samplerate%`,
  and `%__name%` for anything else about the audio
- `%channels%` is `mono`, `stereo` or such as `6ch`; `%channel_mask%` names them, such as `FL FR FC LFE SL SR`
- `%replaygain_track_gain%`, `%replaygain_track_peak%`, `%replaygain_track_peak_db%`, and the same with `album`
- `%length%`, `%length_ex%`, `%length_seconds%`, `%length_seconds_fp%`, `%length_samples%`
- `%filename%`, `%filename_ext%`, `%directoryname%`, `%path%`, `%subsong%`, `%filesize%`,
  `%filesize_natural%`, `%last_modified%`, `%added%`
- `%play_count%` (0 if never), `%first_played%`, `%last_played%`, `%rating%` (1 to 5) and `%rating_stars%`, see [interface.md](interface.md#playback-statistics).
  Without a rating given in the player, `%rating%` is the file's tag of that name
- `%_foobar2000_version%`: the name and version of this player, for patterns that ask

Only for the playing track, such as in the window title and the status bar:

- `%playback_time%`, `%playback_time_remaining%`, and both with `_seconds` at the end. In playlists they go on with the track, too

Older names, as some columns of imported layouts have them: `%_length%` and `%_time_total%` are `%length%`, `%_time_elapsed%` is `%playback_time%`, and
`%_time_remaining%` is `%playback_time_remaining%`, each also with `_seconds`. `%_filesize%` is `%filesize%`.

Only in playlists and for the playing track:

- `%isplaying%`, `%ispaused%`, `%playlist_name%`
- `%list_index%`, `%list_total%`
- `%queue_index%`, `%queue_indexes%` if it is queued more than once, `%queue_total%`; only for queued tracks

## Functions

- Numbers: `add sub mul div mod max min muldiv rand`. Dividing by 0 with `div` or `mod` gives the first number
- Logic: `and or not xor greater longer strcmp stricmp`
- Choices: `if if2 if3 ifequal ifgreater iflonger select`
- Text: `abbr ansi ascii caps caps2 char crc32 crlf cut fix_eol hex insert left len len2 longest lower num
  pad pad_right padcut padcut_right progress progress2 repeat replace right roman rot13 shortest
  strchr strrchr strstr stripprefix substr swapprefix tab trim upper`
- Colours: `rgb hsl blend transition`, see below
- Paths: `directory directory_path ext filename`
- Dates: `date day_of_month month time year`
- Tags as they are: `meta meta_sep meta_num meta_test info channels`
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

## Fonts

These work in the columns of the playlist and in *Item details*, and give nothing elsewhere. Rows do not become higher.

- `$set_font(Sans,14,bold;italic)` gives the text that follows a font, a size in points, and any of `bold`, `italic` and `underline`; `$reset_font()` ends it
- `$set_format(font-size: 14; font-weight: bold)` changes only what it names: also `font-family`, `font-style: italic` and `text-decoration: underline`.
  `$reset_format()` ends it
- `%default_font_size%` and `%default_font_face%` are what the panel has otherwise, as in `$set_format(font-size: $add(%default_font_size%,2))`

## Colours of rows and cells

In the Columns interface, a script says how each row of the playlist looks, and each column can have one more. For example, every second row darker, and a line
below each:

    $ifequal($mod(%_display_index%,2),1,$set_style(back,$offset_colour(%_back%,$rgb(0,0,0),12)),)
    $set_style(frame-bottom,1,$rgb(90,90,90))

- `$set_style(text,colour,selected,unfocused)` and `$set_style(back,...)`: the text and the background, those of selected rows, and those while the window
  is not in use. What is left out stays as it was
- `$set_style(frame-top,1,colour)`: a line at that side of the cell, also `frame-left`, `frame-right` and `frame-bottom`. `0` takes it away
- `$set_style(group-line,0)`: no line beside the titles of groups; `1` and a colour give it one
- `$offset_colour(from,to,amount)` moves each part of a colour towards another by up to 255. `$calculate_blend_target(colour)` is black for
  light colours and white for dark ones
- `%_text%`, `%_back%`, `%_selected_text%`, `%_selected_back%`, and the last two with `_no_focus`: the colours so far
- `%_display_index%` is the row, with headers counted and 0 for the first; `%_is_group%` is set for headers, where the fields are those of their first track
- `%is_dark%` or `%is_light%`, `%_system_year%`, `%_system_month%`, `%_system_day%`, `%_system_day_of_week%` (1 is Sunday), `%_system_hour%` and
  `%_system_julian_day%` work in the text of columns, too

## Where the documentation is not clear

The public documentation of the original leaves these open, so we chose. None was compared with the original itself.

- `%_display_index%` begins at 0, `%_system_day_of_week%` with Sunday, and `$offset_colour` stops at the second colour
- `$div(-7,2)` gives `-3`: what is left over is dropped. `$muldiv` by 0 gives 0
- arithmetic and text functions are true if an argument is
- `$caps` starts a new word after anything but letters, digits and apostrophes
- `$substr(s,from,to)` includes both ends
- `$abbr` drops round brackets and keeps square ones, as in the documented example
- `$ansi` goes by the Western code page of Windows, and gives `?` for what that lacks
- colours in the text given to `$transition` stay as they are, and the last colour goes on after it
- `%replaygain_track_peak_db%` and `%replaygain_album_peak_db%` have two decimals and a sign, such as `-6.02 dB`
