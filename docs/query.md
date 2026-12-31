# Searches

Used in the search box and for autoplaylists. Capital letters matter for the words shown in capitals.

| Query | Finds tracks |
|---|---|
| `abba waterloo` | with both words anywhere in the tags or file name |
| `"dancing queen"` | with exactly that text |
| `artist HAS bach` | whose artist contains the text |
| `genre IS jazz` | with that genre, also as one of several |
| `%bitrate% GREATER 300` | also `LESS` and `EQUAL`; whole numbers |
| `comment PRESENT`, `date MISSING` | with or without the field |
| `date BEFORE 1990`, `AFTER`, `SINCE`, `DURING` | by date; `1990` or `1990-05` stand for the whole year or month |
| `%added% DURING LAST 2 WEEKS` | `SECONDS`, `MINUTES`, `HOURS`, `DAYS` or `WEEKS` |
| `%play_count% GREATER 9`, `%rating% IS 5` | by [playback statistics](interface.md#playback-statistics); `%last_played% MISSING` for what was never played |
| `genre IS jazz AND NOT artist HAS miles` | several of these together, also with `OR` and parentheses |
| `ALL` | all |

Combine with `NOT`, `AND`, `OR` and parentheses; `NOT` binds most tightly, then `AND`. The left side is
a tag, a `%field%`, any [title formatting](titleformat.md), or `*` for every tag. Case and accents do not matter.

End with `SORT BY %album%|%tracknumber%`, `SORT ASCENDING BY ...` or `SORT DESCENDING BY ...` to
order the result. Numbers sort by value, so `Part 2` comes before `Part 10`.

Two choices have not been compared with the original: `AND` and `OR` may be mixed without
parentheses, and `HAS` looks for its text as a whole rather than word by word.
