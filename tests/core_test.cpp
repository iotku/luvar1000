#include "check.h"
#include "core/file_names.h"
#include "core/playlists.h"
#include "core/text.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <unistd.h>

using namespace std::string_literals;
using namespace lv::core;

static bool g_failed = false;

static Track sample() {
    Track t;
    t.path = "/music/The Band/Best Of/03. Caf\u00e9 del Mar.flac";
    t.tags = {{"artist", "The Band"}, {"artist", "Guest"}, {"album artist", "The Band"}, {"title", "Caf\u00e9 del Mar"}, {"album", "Best Of"},
              {"tracknumber", "3/12"}, {"date", "1999-05-01"}, {"genre", "Pop"}, {"genre", "Trip Hop"}};
    t.info = {{"codec", "FLAC"}, {"bitrate", "1020"}, {"samplerate", "44100"}, {"channels", "2"}, {"encoding", "lossless"}};
    t.length = 187.25;
    t.size = 24641536;
    t.modified = 1700000000;
    return t;
}

static void format(const char* source, const std::string& want, int truth = -1) {
    const Value v = TitleFormat(source).evaluate(sample());
    if (v.text != want || (truth >= 0 && v.truth != bool(truth))) {
        std::fprintf(stderr, "%s\n  gave   \"%s\" (%s)\n  wanted \"%s\"\n", source, v.text.c_str(), v.truth ? "true" : "false", want.c_str());
        g_failed = true;
    }
}

static void titleformat() {
    // The language
    format("", "");
    format("%artist% - %title%", "The Band, Guest - Caf\u00e9 del Mar", 1);
    format("%ARTIST%", "The Band, Guest");
    format("%nothing%", "?", 0);
    format("a [b %nothing%] c [d %album%]", "a  c d Best Of");
    format("[plain]", "", 0);
    format("[%nothing% [%album%]]", "? Best Of");
    format("'[%album%]' '' $$ %%", "[%album%] ' $ %");
    format("a\n// a comment, 'unclosed\r\nb", "ab");
    format("a // b", "a // b");
    format("a,b)", "a,b)");
    format("$upper($lower(ABC)d)", "ABCD");
    for (const char* bad : {"[a", "a]", "%a", "'a", "$upper(a", "$upper", "$if(a,b", "$"}) format(bad, "[SYNTAX ERROR IN FORMATTING STRING]");
    format("x$nosuch(a)y", "x[UNKNOWN FUNCTION]y");
    format("$left(a)", "[INVALID $LEFT SYNTAX]");
    CHECK(TitleFormat(std::string(100000, '[')).evaluate(sample()).text == "[SYNTAX ERROR IN FORMATTING STRING]");

    // Fields
    format("%tracknumber%|%track number%|%totaltracks%|%discnumber%", "03|3|12|?");
    format("%track artist%", "The Band, Guest");
    format("%codec% %bitrate%kbps %samplerate%Hz %channels% %__encoding% %__none%", "FLAC 1020kbps 44100Hz stereo lossless ?");
    format("%length%|%length_ex%|%length_seconds%|%length_samples%", "3:07|3:07.250|187|8257725");
    format("%filename%|%filename_ext%|%directoryname%", "03. Caf\u00e9 del Mar|03. Caf\u00e9 del Mar.flac|Best Of");
    format("%filesize%|%filesize_natural%", "24641536|23.5 MB");
    format("%last_modified%", "2023-11-14 22:13:20");
    CHECK(formatTime(3723) == "1:02:03" && formatTime(-5) == "-0:05" && formatTime(59.6) == "1:00" && formatTime(90061) == "1d 1:01:01");
    Track bare;
    bare.path = "/x/.hidden";
    CHECK(TitleFormat("%title%|%artist%|%length%")(bare) == ".hidden|?|?");

    // Functions
    format("$add(1,2,3) $sub(10,3,2) $mul(2,3) $div(7,2) $div(-7,2) $mod(7,3) $div(1,0) $mod(1,0)", "6 5 6 3 -3 1 0 0");
    format("$max(3,9,4) $min(3,9,4) $muldiv(10,2,3) $muldiv(9223372036854775807,2,2)", "9 3 7 9223372036854775807");
    format("$add(9223372036854775807,1)", "-9223372036854775808");
    format("$if(%album%,yes,no)$if(%nothing%,yes,no)$if(%nothing%,yes)", "yesno");
    format("$if2(%nothing%,x) $if3(%nothing%,%none%,%album%,z)", "x Best Of");
    format("$ifequal(2,2,a,b)$ifgreater(1,2,a,b)$iflonger(abc,2,a,b)$select(2,a,b,c)$select(9,a)", "abab");
    format("$if($and(%album%,%title%),1,0)$if($or(%no%,%title%),1,0)$if($not(%no%),1,0)$if($xor(%album%,%title%),1,0)$if($greater(2,1),1,0)", "11101");
    format("$if($strcmp(a,a),1,0)$if($strcmp(a,A),1,0)$if($stricmp(\u00e9,\u00c9),1,0)$if($longer(ab,a),1,0)", "1011");
    format("$caps(hello wORLD don''t) $caps2(hello wORLD)", "Hello World Don't Hello WORLD");
    format("$upper(\u00e9\u0436) $ascii(\u00c9\u00df\u0142\u4e2d)", "\u00c9\u0416 Essl?");
    format("$left(%title%,4)|$right(%title%,3)|$substr(abcdef,2,4)|$substr(abc,5,9)|$cut(abc,9)", "Caf\u00e9|Mar|bcd||abc");
    format("$insert(abc,X,1) $repeat(ab,3) $replace(a-b-c,-,+,c,d) $trim(  a b  )|", "aXbc ababab a+b+d a b|");
    format("$pad(ab,4)|$pad_right(ab,4,.)|$padcut(abcdef,3)|$padcut_right(a,3,0)", "ab  |..ab|abc|00a");
    format("$num(7,3) $num(-7,3) $hex(255) $hex(255,4) $roman(1994)", "007 -07 FF 00FF MCMXCIV");
    format("$abbr('This is a Long Title (12-inch version) [needs tags]')", "TiaLT1v[nt]");
    format("$stripprefix(The Beatles) $swapprefix(the Beatles) $swapprefix(Los Lobos,Los) $stripprefix(Theory)", "Beatles Beatles, the Lobos, Los Theory");
    format("$longest(a,abc,ab) $shortest(ab,a,abc)", "abc a");
    format("$len(\u4e2d\u00e9) $len2(\u4e2d\u00e9) $strchr(abca,a) $strrchr(abca,a) $strstr(abcd,cd) $strstr(a,x)", "2 3 1 4 3 0");
    format("$rot13(Hello) $crc32(123456789) $char(233)$tab()|", "Uryyb 3421780262 \u00e9\t|");
    format("$progress(50,100,5,#,-) $progress2(50,100,4,#,-) $progress(9,0,3,#,-)", "--#-- ##-- #--");
    format("$ext(%path%) $directory(%path%) $directory(%path%,2) $filename(a/b.c)", "flac Best Of The Band b");
    format("$year(%date%) $month(%date%) $day_of_month(%date%) $date(2020-01-02 03:04:05) $time(2020-01-02 03:04:05)", "1999 05 01 2020-01-02 03:04:05");
    format("$meta(genre) $meta(genre,1) $meta_sep(genre,/) $meta_sep(artist,a, & ) $meta_num(genre) $if($meta_test(genre,date),1,0)$if($meta_test(genre,x),1,0)",
           "Pop, Trip Hop Trip Hop Pop/Trip Hop The Band & Guest 2 10");
    format("$info(samplerate) $put(x,1)$puts(y,2)$get(y)$get(x)$get(z)", "44100 121");
    format("[$upper(%nothing%)][$len(%album%)]", "7");

    const TitleFormat::Extra extra = [](std::string_view n) -> std::optional<Value> { if (n == "list_index") return Value{"07", true}; return std::nullopt; };
    CHECK(TitleFormat("%list_index%. %album%")(sample(), extra) == "07. Best Of");

    // Nothing a user can type may crash or hang.
    std::mt19937 r(1);
    const char* parts[] = {"$", "$if(", "$repeat(", "$num(", "%", "%artist%", "[", "]", "(", ")", ",", "'", "a", "-9", "99999999999999999999", "\n", "//", "\xFF", "\u00e9", "$left(", "$pad(", "$substr(", "$progress(", "$meta(", "$insert("};
    for (int i = 0; i < 200000; ++i) {
        std::string s;
        for (int n = int(r() % 16); n > 0; --n) s += parts[r() % std::size(parts)];
        if (s.find("$repeat(") != s.npos && i % 50) continue; // slow with huge counts
        TitleFormat f(s);
        (void)f(sample());
    }
}

static bool matches(const char* q, int64_t now = 0) { return Query(q).matches(sample(), now); }

static void query() {
    for (const char* yes : {"ALL", "band", "cafe MAR", "best guest", "\"best of\"", "artist HAS band", "artist IS guest", "genre IS \"trip hop\"", "genre IS trip hop",
                            "%album artist% IS the band", "album artist IS the band", "* HAS trip", "NOT zappa", "artist HAS zappa OR album HAS best", "band AND best",
                            "zappa AND zappa OR band", "(zappa OR band) AND NOT genre HAS rock", "%length_seconds% GREATER 180", "tracknumber EQUAL 3", "%bitrate% LESS 2000",
                            "date DURING 1999", "date DURING 1999-05", "date BEFORE 2000", "date AFTER 1998", "date SINCE 1999", "genre PRESENT", "comment MISSING",
                            "\"$upper(%album%)\" IS best of", "\"[%comment%]\" MISSING", "NOT NOT band", "03. cafe", "date BEFORE 1999-06"})
        if (!matches(yes)) { std::fprintf(stderr, "should match: %s\n", yes); g_failed = true; }
    for (const char* no : {"", "zappa", "band zappa", "\"of best\"", "artist IS band", "genre IS trip", "NOT band", "band AND zappa", "zappa OR zappa", "NOT (zappa OR band)",
                           "date AFTER 1999", "date BEFORE 1999", "date DURING 2000", "date SINCE 2000", "comment PRESENT", "comment HAS x", "%nothing% IS ?", "NOT ALL", "%length_seconds% LESS 187"})
        if (matches(no)) { std::fprintf(stderr, "should not match: %s\n", no); g_failed = true; }
    CHECK(matches("%last_modified% DURING LAST 2 DAYS", 1700000000 + 86400) && matches("%last_modified% DURING LAST WEEK", 1700000000 + 86400));
    CHECK(!matches("%last_modified% DURING LAST 23 HOURS", 1700000000 + 86400) && !matches("%last_modified% DURING LAST 2 DAYS", 1600000000));
    for (const char* bad : {"\"a", "(a", "a)", "a AND", "AND a", "NOT", "a IS", "OR", "()", "a DURING LAST", "a DURING LAST 2", "a IS b IS c", "a SORT BY "}) {
        bool threw = false;
        try { Query q(bad); } catch (const QueryError&) { threw = true; }
        if (!threw) { std::fprintf(stderr, "should be refused: %s\n", bad); g_failed = true; }
    }

    std::vector<Track> list(4, sample());
    const char* titles[] = {"Part 10", "part 2", "\u00c9tude", "Zebra"};
    for (size_t i = 0; i < 4; ++i) list[i].tags = {{"title", titles[i]}};
    CHECK((Query("ALL SORT BY title").select(list, 0) == std::vector<size_t>{2, 1, 0, 3}));
    CHECK((Query("NOT zebra SORT DESCENDING BY %title%").select(list, 0) == std::vector<size_t>{0, 1, 2}));
    CHECK((Query("SORT BY \"$right(%title%,1)\"").select(list, 0) == std::vector<size_t>{0, 1, 3, 2}));
    CHECK((Query("part").select(list, 0) == std::vector<size_t>{0, 1}));
    // On several threads the order is the same
    std::vector<Track> many(20001);
    std::vector<size_t> sevens;
    for (size_t i = 0; i < many.size(); ++i) {
        many[i].tags = {{"title", i % 7 ? "other" : "CAF\u00c9 seven"}};
        if (i % 7 == 0) sevens.push_back(i);
    }
    CHECK(Query("seven cafe").select(many, 0) == sevens && Query("ALL").select(many, 0).size() == many.size() && Query("seven").select({}, 0).empty());
    CHECK(compareFolded("track 2", "track 10") < 0 && compareNatural("TRACK 02", "track 2") == 0 && compareNatural("\u00c9a", "eb") < 0);
    CHECK(compareNatural("a01", "a1") == 0 && compareNatural("a", "ab") < 0 && compareNatural("9", "10") < 0 && compareNatural("99999999999999999999999", "100000000000000000000000") < 0);

    std::mt19937 r(2);
    const char* parts[] = {"AND", "OR", "NOT", "(", ")", "\"", "a", "%", "%date%", "HAS", "IS", "DURING", "LAST", "2", "WEEKS", "SORT BY", "ALL", "PRESENT", "\xFF"};
    for (int i = 0; i < 200000; ++i) {
        std::string s;
        for (int n = int(r() % 12); n > 0; --n) { s += parts[r() % std::size(parts)]; if (r() % 4) s += ' '; }
        try { Query(s).matches(sample(), 5); } catch (const QueryError&) {}
    }
}

static void text() {
    CHECK(encode(decode("a\u00e9\u4e2d\U0001F600")) == "a\u00e9\u4e2d\U0001F600");
    CHECK(decode("\xC0\x80\xED\xA0\x80\xF5\xE4\xB8") == std::u32string(8, U'\uFFFD'));
    CHECK(fold("\u00c9TUDE \u0141\u00f3d\u017a \u00c6on e\u0301") == "etude lodz aeon e");
    CHECK(lower("\u0416\u03a9\u00c9") == "\u0436\u03c9\u00e9");
    CHECK(toInteger(" -12x") == -12 && toInteger("x") == 0 && toInteger("99999999999999999999") == 9223372036854775807LL);
}

static TrackRef track(const std::string& title, const std::string& album = "x") {
    Track t;
    t.path = "/m/" + album + "/" + title + ".flac";
    t.tags = {{"title", title}, {"album", album}};
    return std::make_shared<const Track>(std::move(t));
}
static std::string titles(const Playlists& p, uint64_t list) {
    std::string out;
    for (auto& i : p.find(list)->items) out += i.track->values("title").at(0);
    return out;
}
static std::vector<TrackRef> letters(const char* s) {
    std::vector<TrackRef> out;
    for (; *s; ++s) out.push_back(track(std::string(1, *s)));
    return out;
}
static std::string name(const TrackRef& t) { return t ? t->values("title").at(0) : "-"; }

static void playlists() {
    Playlists p(1);
    const auto a = p.create("A"), b = p.create("B");
    CHECK(p.insert(a, 0, letters("cab")) && p.insert(a, 1, letters("X")) && p.insert(a, 99, letters("Z")) && titles(p, a) == "cXabZ");
    CHECK(!p.erase(a, {5}) && !p.insert(77, 0, letters("a")) && p.erase(a, {4, 1, 1}) && titles(p, a) == "cab");
    CHECK(p.undo(a) && titles(p, a) == "cXabZ" && p.undo(a) && p.undo(a) && titles(p, a) == "cab" && p.redo(a) && titles(p, a) == "cXab");
    CHECK(p.moveItems(a, {0, 3}, 2) && titles(p, a) == "Xcba" && !p.redo(a));
    CHECK(p.moveItems(a, {0}, 4) && titles(p, a) == "cbaX" && p.moveItems(a, {2, 3}, 0) && titles(p, a) == "aXcb");
    CHECK(p.sort(a, TitleFormat("%title%")) && titles(p, a) == "abcX" && p.sort(a, TitleFormat("%title%"), true, {0, 2}) && titles(p, a) == "cbaX");
    CHECK(p.reverse(a) && titles(p, a) == "Xabc" && p.shuffle(a, {0, 1}) && titles(p, a).substr(2) == "bc");
    p.move(b, 0);
    p.rename(b, "Bee");
    CHECK(p.all()[0].name == "Bee");
    p.remove(b);
    CHECK(p.all().size() == 1 && p.restore() == b && p.all()[0].id == b && p.restore() == 0);

    // Entries read after they were added: one that holds two tracks, one that holds none
    {
        Playlists q(1);
        const auto l = q.create("L");
        const auto two = track("2"), none = track("0"), one = track("1");
        q.insert(l, 0, {none, two, one});
        CHECK(name(q.play(l, 0)) == "0" && q.enqueue(l, 1) && q.enqueue(l, 0));
        q.erase(l, {2});
        const auto id = q.find(l)->items[1].id;
        q.fill({{two.get(), {track("a"), track("b")}}, {none.get(), {}}});
        CHECK(titles(q, l) == "ab" && q.find(l)->items[0].id == id && q.find(l)->items[1].id != id);
        const auto second = q.find(l)->items[1].id;
        CHECK(q.queue().size() == 1 && name(q.queue()[0].track) == "a");
        CHECK(q.undo(l) && titles(q, l) == "ab1" && q.find(l)->items[1].id == second && q.redo(l) && titles(q, l) == "ab");
        q.clearQueue();
        CHECK(name(q.next(true)) == "a"); // the playing entry is gone, so what followed it
    }

    // Autoplaylists
    auto library = std::make_shared<std::vector<Track>>();
    for (const char* t : {"d", "b", "c"}) library->push_back(*track(t));
    CHECK_THROWS(p.setQuery(b, "title IS", false), QueryError);
    p.setQuery(b, "NOT title IS c SORT BY %title%", true);
    p.refresh(library, 0);
    CHECK(titles(p, b) == "bd" && !p.insert(b, 0, letters("x")) && !p.erase(b, {0}) && !p.sort(b, TitleFormat("%title%")));
    const auto id = p.find(b)->items[0].id, revision = p.find(b)->revision;
    p.refresh(library, 0);
    CHECK(p.find(b)->revision == revision);
    auto newer = std::make_shared<std::vector<Track>>(*library);
    newer->push_back(*track("a"));
    (*newer)[1].tags.emplace_back("genre", "g");
    p.refresh(newer, 0);
    CHECK(titles(p, b) == "abd" && p.find(b)->items[1].id == id && p.find(b)->items[1].track->has("genre") && p.find(b)->revision != revision);
    p.setQuery(b, "ALL", false);
    newer = std::make_shared<std::vector<Track>>(*newer);
    newer->erase(newer->begin());
    newer->insert(newer->begin(), *track("e"));
    p.refresh(newer, 0);
    CHECK(titles(p, b) == "abec"); // kept in place, new ones after
    p.setQuery(b, "", false);
    CHECK(p.insert(b, 0, letters("x")) && titles(p, b) == "xabec");

    // Nothing holds on to a library that was replaced
    {
        Playlists q(1);
        const auto l = q.create("L"), gone = q.create("G");
        auto old = std::make_shared<std::vector<Track>>();
        for (const char* t : {"a", "b", "c"}) { old->push_back(*track(t)); old->back().added = 5; }
        const std::weak_ptr<std::vector<Track>> watched = old;
        const auto from = [&](size_t i) { return TrackRef(old, &(*old)[i]); };
        q.insert(l, 0, {from(0), from(1), from(2)});
        q.insert(gone, 0, {from(1)});
        q.remove(gone);
        CHECK(q.enqueue(l, 1) && q.erase(l, {0, 2}));
        TrackRef kept = from(2), none;
        auto now = std::make_shared<std::vector<Track>>(old->begin(), old->begin() + 2);
        (*now)[1].tags.emplace_back("genre", "g");
        q.refresh(now, 0, {&kept, &none});
        old.reset();
        CHECK(watched.expired() && name(kept) == "c" && !none && q.queue()[0].track->has("genre"));
        CHECK(q.undo(l) && titles(q, l) == "abc" && q.find(l)->items[1].track.get() == &(*now)[1] && q.find(l)->items[2].track == kept);
        CHECK(q.restore() == gone && q.find(gone)->items[0].track->has("genre"));
    }
}

static void playback() {
    Playlists p(1);
    const auto a = p.create("A"), b = p.create("B");
    p.insert(a, 0, letters("abcdef"));
    p.insert(b, 0, letters("xy"));
    CHECK(!p.next(true) && !p.previous() && !p.play(a, 6));
    CHECK(name(p.play(a, 0)) == "a" && name(p.next(false)) == "b" && name(p.previous()) == "a" && !p.previous());
    // Edits while playing
    p.play(a, 2);
    p.moveItems(a, {2}, 0); // cabdef
    CHECK(p.playing().index == 0 && name(p.next(false)) == "a");
    p.erase(a, {0, 1, 2}); // def; "a" is gone, and what stood before it
    CHECK(p.playing().index == SIZE_MAX && name(p.next(false)) == "d");
    p.next(false);
    p.erase(a, {1}); // df
    CHECK(name(p.next(false)) == "f" && !p.next(false));
    p.undo(a);
    CHECK(titles(p, a) == "def" && p.playing().index == 2);
    p.erase(a, {2});
    CHECK(!p.next(false) && name(p.previous()) == "e");
    p.remove(a);
    CHECK(!p.next(false));
    p.restore();
    CHECK(p.playing().index == 1 && !p.next(false));

    // Repeating
    p.order = Order::RepeatPlaylist;
    CHECK(name(p.next(false)) == "d" && name(p.previous()) == "e");
    p.order = Order::RepeatTrack;
    CHECK(name(p.next(false)) == "e" && !p.next(true));

    // The queue
    p.order = Order::Default;
    p.play(a, 0);
    CHECK(p.enqueue(b, 0) && !p.enqueue(b, 9));
    p.enqueue(track("q"));
    CHECK(name(p.next(false)) == "x" && p.playing().list == b && name(p.next(false)) == "q" && name(p.next(false)) == "y" && p.queue().empty());
    p.enqueue(a, 0);
    p.enqueue(a, 1);
    p.unqueue(0);
    p.erase(a, {1});
    CHECK(name(p.next(false)) == "e" && !p.next(false) && p.playing().list == b); // still plays, though its entry is gone

    // Shuffled orders: everything once per round, albums whole
    const auto c = p.create("C");
    std::vector<TrackRef> many;
    for (int i = 0; i < 40; ++i) many.push_back(track("t" + std::to_string(i), "album" + std::to_string(i / 4)));
    p.insert(c, 0, many);
    for (const Order o : {Order::ShuffleTracks, Order::ShuffleAlbums, Order::ShuffleFolders}) {
        p.order = o;
        p.play(c, 0);
        std::set<size_t> seen{0};
        std::vector<size_t> sequence{0};
        for (int i = 1; i < 40; ++i) { p.next(false); sequence.push_back(p.playing().index); seen.insert(sequence.back()); }
        CHECK(seen.size() == 40 && !std::is_sorted(sequence.begin(), sequence.end()));
        if (o != Order::ShuffleTracks) for (size_t i = 0; i < 40; ++i) CHECK(sequence[i] == sequence[i / 4 * 4] + i % 4);
        CHECK(p.next(false) && p.playing().index == 0 && p.previous() && p.playing().index == sequence.back());
    }
    p.order = Order::Random;
    p.play(c, 5);
    std::vector<size_t> sequence{5};
    for (int i = 0; i < 200; ++i) { p.next(false); CHECK(p.playing().index != sequence.back()); sequence.push_back(p.playing().index); }
    for (size_t i = 200; i-- > 0;) CHECK(p.previous() && p.playing().index == sequence[i]);
    CHECK((std::set<size_t>(sequence.begin(), sequence.end()).size() > 30));

    // Any mix of calls must hold together.
    std::mt19937 r(3);
    for (int i = 0; i < 20000; ++i) {
        const size_t n = p.find(c)->items.size(), at = n ? r() % n : 0;
        p.order = Order(r() % 7);
        switch (r() % 12) {
        case 0: p.insert(c, at, letters("mno")); break;
        case 1: p.erase(c, {at, r() % 50}); break;
        case 2: p.moveItems(c, {at}, r() % 50); break;
        case 3: p.undo(c); break;
        case 4: p.redo(c); break;
        case 5: p.play(c, at); break;
        case 6: p.enqueue(c, at); break;
        case 7: p.previous(); break;
        case 8: if (n > 60) p.erase(c, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}); break;
        case 9: p.shuffle(c); break;
        default: p.next(r() % 2);
        }
    }
}

static void playlistFiles() {
    namespace fs = std::filesystem;
    char dir[] = "/tmp/luvar-playlists-XXXXXX";
    CHECK(mkdtemp(dir));
    const std::string d = fs::canonical(dir);
    fs::create_directories(d + "/sub");
    std::ofstream(d + "/sub/w.mp3");
    std::ofstream(d + "/a.m3u") << "\xEF\xBB\xBF#EXTM3U\r\n#EXTINF:123,Ann - One\r\nsub\\w.mp3\r\n\r\n#comment\r\n/abs/x.flac\r\n#EXTINF:-1,Radio\r\nhttp://host/stream\r\nfile:///a%20b.mp3\r\n../up.ogg";
    auto t = readPlaylistFile(d + "/a.m3u");
    CHECK(t.size() == 5 && t[0].path == d + "/sub/w.mp3" && t[0].length == 123 && t[0].values("title")[0] == "Ann - One" && t[1].path == "/abs/x.flac" && t[1].tags.empty());
    CHECK(t[2].path == "http://host/stream" && t[2].length == 0 && t[3].path == "/a b.mp3" && t[4].path == fs::path(d).parent_path().string() + "/up.ogg");
    std::ofstream(d + "/a.PLS") << "[playlist]\nFile2=b.mp3\nFile1=a.mp3\nTitle1=First\nLength1=9\nTitle3=lost\nNumberOfEntries=2\nVersion=2\n";
    t = readPlaylistFile(d + "/a.PLS");
    CHECK(t.size() == 2 && t[0].path == d + "/a.mp3" && t[0].values("title")[0] == "First" && t[0].length == 9 && t[1].path == d + "/b.mp3");
    CHECK_THROWS(readPlaylistFile(d + "/none.m3u"), std::runtime_error);
    t = readWebPlaylist("#EXTM3U\n#EXTINF:-1,One\none.mp3\n/two\r\nHTTPS://c.d/x\nfile:///etc/passwd\nsmb://nas/x\n", "http://a.b/r/list.m3u?x=/y");
    CHECK(t.size() == 3 && t[0].path == "http://a.b/r/one.mp3" && t[0].values("title")[0] == "One" && t[1].path == "http://a.b/two" && t[2].path == "HTTPS://c.d/x");

    std::vector<Item> items;
    const std::string paths[] = {d + "/sub/w.mp3", d + "/#odd.mp3", d + "/ends in space ", "/else/where.flac", d + "x/near.mp3"};
    for (auto& p : paths) { Track x; x.path = p; x.length = 61.4; x.tags = {{"artist", "A"}, {"title", "T\nU"}}; items.push_back({1, std::make_shared<const Track>(x)}); }
    writePlaylistFile(d + "/out.m3u8", items);
    t = readPlaylistFile(d + "/out.m3u8");
    CHECK(t.size() == 5 && t[0].length == 61 && t[0].values("title")[0] == "A - T U");
    for (size_t i = 0; i < 5; ++i) CHECK(t[i].path == paths[i]);
    std::ifstream in(d + "/out.m3u8");
    std::string all(std::istreambuf_iterator<char>(in), {});
    CHECK(all.find("\nsub/w.mp3\n") != all.npos);
    CHECK_THROWS(writePlaylistFile(d + "/none/x.m3u8", items), std::runtime_error);
    fs::remove_all(d);
}

static void fields() {
    const Fields::List all = {{"artist", "A"}, {"artist", ""}, {"", "no name"}, {"my own", "x"}, {"\x80 raw", "\xFF"}, {"\x01", "1"}, {"title", "Caf\u00e9"}};
    const Fields f = all;
    CHECK(f.list() == all && Fields::unpack(f.pack()) == f && Fields::unpack(f.pack()).list() == all);
    CHECK(f.pack().substr(0, 9) == std::string("artist\0A\0", 9)); // as databases made before have it
    CHECK(Fields().empty() && Fields().list().empty() && Fields(Fields::List{}).empty() && Fields::unpack("").empty() && Fields() == Fields::unpack("cut off"));
    CHECK(Fields({{"a\0b"s, "c\0d"s}}).list() == (Fields::List{{"a", "c"}}));
    CHECK(Fields::unpack("a\0b\0c"s).list() == (Fields::List{{"a", "b"}}));
    Fields copy = f, other;
    copy.emplace_back("genre", "g");
    CHECK(f.list() == all && copy.list().size() == all.size() + 1 && copy != f);
    other = copy;
    copy = std::move(other);
    copy = *&copy;
    CHECK(copy.list().back().second == "g" && other.empty());

    // Packed together, what an album has in common is there once
    const auto album = [](int n) { return Fields(Fields::List{{"album", "The Same"}, {"title", "Song " + std::to_string(n)}, {"artist", "A"}, {"\x02 own", std::string(size_t(n), 'x')}}); };
    std::vector<Fields> many;
    std::vector<Path> paths;
    {
        Packer packer(300);
        for (int n = 0; n < 200; ++n) { many.push_back(packer.fields(album(n).pack())); paths.push_back(packer.path("/m/The Same/" + std::to_string(n) + ".flac")); }
        many.push_back(packer.fields(""));
    }
    for (int n = 0; n < 200; ++n) CHECK(many[size_t(n)] == album(n) && many[size_t(n)].list() == album(n).list() && paths[size_t(n)] == "/m/The Same/" + std::to_string(n) + ".flac");
    CHECK(many.back().empty() && many[1] != many[2] && paths[1] != paths[2]);
    const Fields last = many[199];
    many.clear();
    CHECK(last == album(199));
    for (const char* p : {"", "a", "/", "/a", "a/", "a/b", "/a/b/", "//", "http://h/x"}) CHECK(Path(p) == p && Path(p).empty() == !*p && Packer().path(p).str() == p);
}

static void fileNames() {
    Track t;
    t.path = "/m/x.flac";
    t.tags = {{"artist", "AC/DC"}, {"title", "../..//a:b?\n"}, {"album", " . "}, {"long", std::string(150, 'x') + "\u4e2d\u4e2d" + std::string(150, 'y')}};
    const auto name = [&](const char* f, bool portable = false) { return fileName(TitleFormat(f), t, portable); };
    CHECK(name("%artist%/%title%") == "AC-DC/_.-..--a:b?_");
    CHECK(name("%artist%/%title%", true) == "AC-DC/_.-..--a_b__");
    CHECK(name("/a//../ b /%filename%") == "a/_./b/x");
    CHECK(name("aux.x/com1/comet./n", true) == "_aux.x/_com1/comet/n" && name("comet.") == "comet.");
    CHECK(name("%long%%long%").size() <= 230 && decode(name("%long%%long%")).find(U'\uFFFD') == std::u32string::npos);
    CHECK(name("$directory(%path%)/%title%").rfind("m/", 0) == 0);
    for (const char* bad : {"", "a/", " ", "[%nothing%]"}) CHECK_THROWS(name(bad), std::runtime_error);
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string t = argv[1];
    setenv("TZ", "UTC", 1);
    tzset();
    if (t == "text") text();
    else if (t == "titleformat") titleformat();
    else if (t == "query") query();
    else if (t == "playlists") playlists();
    else if (t == "playback") playback();
    else if (t == "playlist_files") playlistFiles();
    else if (t == "file_names") fileNames();
    else if (t == "fields") fields();
    else return 2;
    return g_failed;
}
