#include "check.h"
#include "core/file_names.h"
#include "core/moved_files.h"
#include "core/playlists.h"
#include "core/statistics.h"
#include "core/text.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    // Colours: nothing, unless someone can show them
    format("$rgb(1,2,3)a$rgb()", "a", 0);
    format("[$rgb(1,2,3)]$transition(%album%,$rgb(0,0,0),$rgb(9,9,9))$blend($rgb(),$rgb(),1,2)$hsl(1,2,3)", "Best Of", 1);
    format("$rgb(", "[SYNTAX ERROR IN FORMATTING STRING]");
    const auto shown = [](const char* pattern) {
        std::string s = TitleFormat(pattern)(Track{}, [](std::string_view name) { return name == TitleFormat::kColours ? std::optional(Value{"", true}) : std::nullopt; });
        for (char& c : s) if (c == 3) c = '#';
        return s;
    };
    CHECK(shown("$rgb(255,128,0)a$rgb()b") == "#0080FF#a##b" && shown("$rgb(300,-1,0,1,2,3)") == "#0000FF|030201#" && shown("[$rgb(1,2,3)x]").empty());
    CHECK(shown("$hsl(0,240,120)$hsl(80,240,120)$hsl(160,240,120)$hsl(9,0,240)") == "#0000FF##00FF00##FF0000##FFFFFF#");
    CHECK(shown("$blend($rgb(0,0,0),$rgb(200,100,50),1,2)") == "#193264#" && shown("$blend($rgb(1,1,1),$rgb(2,2,2),9,3)") == "#020202#" && shown("$blend($rgb(1,1,1),$rgb(2,2,2),1,0)") == "#010101#");
    CHECK(shown("$transition(abc,$rgb(0,0,0),$rgb(2,4,6))") == "#000000#a#030201#b#060402#c" && shown("$transition(a,$rgb(1,1,1),$rgb(2,2,2))") == "#010101#a" && shown("$transition(ab,x,$rgb(2,2,2))") == "ab");
    // What a script says about a cell, for those who ask for it
    CHECK(shown("$offset_colour($rgb(10,200,5),$rgb(255,255,255),20)") == "#19DC1E#" && shown("$offset_colour($rgb(10,200,5),$rgb(0,0,0),20)") == "#00B400#" && shown("$offset_colour($rgb(9,9,9),$rgb(9,9,9),999)") == "#090909#");
    CHECK(shown("$calculate_blend_target($rgb(200,100,90))$calculate_blend_target($rgb(100,100,100))") == "#000000##FFFFFF#" && shown("$set_style(text,$rgb(1,2,3))").empty());
    format("$set_font(Sans,$add(10,4),bold)a[$set_format(font-size: 3)]$reset_font()$reset_format()", "a", 0);
    CHECK(TitleFormat("$set_font(Sans,$add(10,4),bold;italic)a$reset_font()$set_format(font-size: 3, x)")(Track{}, [](std::string_view name) { return name == TitleFormat::kFonts ? std::optional(Value{"", true}) : std::nullopt; })
          == "\6" "fSans\5" "14\5" "bold;italic\6a\6r\6\6sfont-size: 3\5 x\6");
    format("$set_style(text,$rgb(1,2,3))a$offset_colour($rgb(1,1,1),$rgb(2,2,2),1)$calculate_blend_target($rgb(1,1,1))", "a", 0);
    CHECK(TitleFormat("$set_style(back,%title%)x")(sample(), [](std::string_view n) { return n == TitleFormat::kStyles ? std::optional(Value{"", true}) : std::nullopt; }).starts_with("\4back\5"));
    for (const char* bad : {"[a", "a]", "%a", "'a", "$upper(a", "$upper", "$if(a,b", "$"}) format(bad, "[SYNTAX ERROR IN FORMATTING STRING]");
    format("x$nosuch(a)y", "x[UNKNOWN FUNCTION]y");
    format("$left(a)", "[INVALID $LEFT SYNTAX]");
    CHECK(TitleFormat(std::string(100000, '[')).evaluate(sample()).text == "[SYNTAX ERROR IN FORMATTING STRING]");

    // Fields
    format("%tracknumber%|%track number%|%totaltracks%|%discnumber%", "03|3|12|?");
    format("%track artist%", "The Band, Guest");
    format("%codec% %bitrate%kbps %samplerate%Hz %channels% %__encoding% %__none%", "FLAC 1020kbps 44100Hz stereo lossless ?");
    format("%length%|%length_ex%|%length_seconds%|%length_samples%", "3:07|3:07.250|187|8257725");
    // Names from before, which other players' columns still have
    format("[%_time_elapsed% / ]%_length%|%_time_total%|%_length_seconds%|%_time_total_seconds%|%_filesize%", "3:07|3:07|187|187|24641536");
    CHECK(TitleFormat("%_time_elapsed%[ %_time_remaining%]").evaluate(sample(), [](std::string_view name) { return name == "playback_time" ? std::optional(Value{"0:05", true}) : std::nullopt; }).text == "0:05");
    CHECK(TitleFormat("%_length%").evaluate(sample(), [](std::string_view name) { return name == "_length" ? std::optional(Value{"own", true}) : std::nullopt; }).text == "own");
    format("%filename%|%filename_ext%|%directoryname%", "03. Caf\u00e9 del Mar|03. Caf\u00e9 del Mar.flac|Best Of");
    format("%filesize%|%filesize_natural%", "24641536|23.5 MB");
    format("%last_modified%", "2023-11-14 22:13:20");
    CHECK(formatTime(3723) == "1:02:03" && formatTime(-5) == "-0:05" && formatTime(59.6) == "1:00" && formatTime(90061) == "1d 1:01:01");
    Track bare;
    bare.path = "/x/.hidden";
    CHECK(TitleFormat("%title%|%artist%|%length%")(bare) == ".hidden|?|?");

    format("$channels() %channel_mask% %codec_long% %replaygain_album_peak_db%", "stereo FL FR FLAC ?");
    format("%_foobar2000_version%", APP_NAME " " APP_VERSION);
    CHECK(TitleFormat("%codec%|%codec_long%|%channel_mask%")(bare) == "?|?|?");
    bare.path = "/x/a.Mp3";
    bare.info = {{"channels", "6"}, {"codec_profile", "CBR"}, {"channel_mask", "FL FR FC LFE SL SR"}};
    bare.tags = {{"replaygain_track_peak", "0.5"}, {"replaygain_album_peak", "1.000000"}};
    CHECK(TitleFormat("%codec%|%codec_long%|%channel_mask%|%replaygain_track_peak_db%|%replaygain_album_peak_db%")(bare) == "MP3|MP3 / CBR|FL FR FC LFE SL SR|-6.02 dB|+0.00 dB");
    bare.info = {{"channels", "6"}};
    CHECK(TitleFormat("$channels() %channel_mask%")(bare) == "6ch FL FR FC LFE BL BR");
    bare.path = "http://example.com";
    CHECK(TitleFormat("%codec%")(bare) == "?");

    // Functions
    format("$add(1,2,3) $sub(10,3,2) $mul(2,3) $div(7,2) $div(-7,2) $mod(7,3) $div(5,0) $mod(5,0) $div(100,5,2) $mod(-7,3)", "6 5 6 3 -3 1 5 5 10 -1");
    format("$muldiv(-10,2,3) $muldiv(10,-1,4) $muldiv(1,1,-3) $muldiv(5,1,0) $muldiv(9223372036854775807,9223372036854775807,9223372036854775807)", "-7 -3 0 0 9223372036854775807");
    format("$muldiv(-9223372036854775807,4,1) $muldiv(9223372036854775806,3,9223372036854775807) $muldiv(-9223372036854775808,1,-1)", "-9223372036854775808 3 9223372036854775807");
    format("$max(3,9,4) $min(3,9,4) $muldiv(10,2,3) $muldiv(9223372036854775807,2,2)", "9 3 7 9223372036854775807");
    format("$add(9223372036854775807,1)", "-9223372036854775808");
    format("$if(%album%,yes,no)$if(%nothing%,yes,no)$if(%nothing%,yes)", "yesno");
    format("$if2(%nothing%,x) $if3(%nothing%,%none%,%album%,z)", "x Best Of");
    format("$ifequal(2,2,a,b)$ifgreater(1,2,a,b)$iflonger(abc,2,a,b)$select(2,a,b,c)$select(9,a)", "abab");
    format("$if($and(%album%,%title%),1,0)$if($or(%no%,%title%),1,0)$if($not(%no%),1,0)$if($xor(%album%,%title%),1,0)$if($greater(2,1),1,0)", "11101");
    format("$if($strcmp(a,a),1,0)$if($strcmp(a,A),1,0)$if($stricmp(\u00e9,\u00c9),1,0)$if($longer(ab,a),1,0)", "1011");
    format("$caps(hello wORLD don''t) $caps2(hello wORLD)", "Hello World Don't Hello WORLD");
    format("$upper(\u00e9\u0436) $ascii(\u00c9\u00df\u0142\u4e2d)", "\u00c9\u0416 Essl?");
    format("$ansi(\u00c9\u00df\u20ac\u0107\u4e2d)", "\u00c9\u00df\u20acc?");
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
    CHECK(normalAddress("Https://Me:Pw@Host/A?u=HTTP://b") == "https://Me:Pw@Host/A?u=HTTP://b" && normalAddress("ICY://h/") == "http://h/" && normalAddress("shout://h") == "http://h");
    for (const char* same : {"/M/HTTP://x", "://x", "C:\\Music", "", "M/Http://x", "C://Music"}) CHECK(normalAddress(same) == same);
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
    { // Within groups, which come together where they begin
        Playlists p(1);
        const auto g = p.create("G");
        std::vector<TrackRef> all;
        for (const char* s : {"b1x", "a2y", "b1y", "a1x", "b2x", "b1a", "a2b"}) { // title: all, album: the first letter, disc: the second
            Track t;
            t.tags = {{"title", s}, {"album", std::string(1, s[0])}, {"discnumber", std::string(1, s[1])}};
            all.push_back(std::make_shared<const Track>(t));
        }
        const auto names = [&] { std::string out; for (auto& i : p.find(g)->items) out += name(i.track) + " "; return out; };
        const std::vector<TitleFormat> album{TitleFormat("%album%")}, both{TitleFormat("%album%"), TitleFormat("%discnumber%")};
        p.insert(g, 0, all);
        CHECK(p.sort(g, TitleFormat("$right(%title%,1)"), false, {}, album) && names() == "b1a b1x b2x b1y a2b a1x a2y ");
        CHECK(p.sort(g, TitleFormat("$right(%title%,1)"), true, {}, both) && names() == "b1y b1x b1a b2x a2y a2b a1x ");
        CHECK(p.sort(g, TitleFormat("%album%"), false, {}, album) && names() == "b1y b1x b1a b2x a2y a2b a1x "); // the same in each group
        p.undo(g); p.undo(g);
        CHECK(names() == "b1a b1x b2x b1y a2b a1x a2y ");
    }
    p.move(b, 0);
    p.rename(b, "Bee");
    CHECK(p.all()[0].name == "Bee");
    p.remove(b);
    CHECK(p.all().size() == 1 && p.restore() == b && p.all()[0].id == b && p.restore() == 0);

    // What only undoing needs can be kept elsewhere. It follows what happens to its tracks, once it is back
    {
        Playlists q(1);
        std::map<uint64_t, std::vector<Item>> stored;
        bool works = true;
        q.fetch = [&](uint64_t key, std::vector<Item>& items) { if (works) items = stored.at(key); return works; };
        const std::chrono::seconds none(0);
        const auto store = [&](uint64_t key) { // as if written, and read again
            auto left = q.leave(key);
            CHECK(left && left->size() == 1 && !q.leave(key) && q.away().count(key));
            for (auto& i : left->front().items) stored[key].push_back({i.id, std::make_shared<const Track>(*i.track)});
            const std::weak_ptr<const Track> watched = left->front().items[0].track;
            q.moved({{left->front().items[0].track->path, "/new/first"}}); // while it is written
            left.reset();
            CHECK(!watched.expired());
            q.left(key, true);
            CHECK(watched.expired());
        };
        const auto l = q.create("L"), m = q.create("M");
        q.insert(l, 0, letters("abcd"));
        CHECK(q.unused(1, none).empty());
        q.reverse(l);
        CHECK(q.unused(1, none).empty()); // the same tracks are in use
        q.erase(l, {0, 1, 2, 3});
        CHECK(q.unused(5, none).empty() && q.unused(1, std::chrono::hours(1)).empty());
        const auto keys = q.unused(1, none);
        CHECK(keys.size() == 2); // the order before, and what was erased
        for (const uint64_t key : keys) store(key);
        CHECK(q.unused(1, none).empty() && q.away().size() == 2);
        Track again = *stored[keys[1]][1].track;
        again.tags.emplace_back("mood", "m");
        q.update({again}); // and after that
        // An entry read later that holds none moves what is undone before it
        q.insert(l, 0, letters("12"));
        q.fill({{q.find(l)->items[0].track.get(), {}}});
        CHECK(titles(q, l) == "2" && q.undo(l) && titles(q, l) == "");
        works = false;
        CHECK(!q.undo(l) && q.find(l)->items.empty() && !q.cameBack());
        works = true;
        CHECK(q.undo(l) && titles(q, l) == "dcba" && q.cameBack() && !q.cameBack());
        CHECK(q.find(l)->items[0].track->path == "/new/first" && q.find(l)->items[1].track->has("mood") && q.away().size() == 1);
        CHECK(q.undo(l) && titles(q, l) == "abcd" && q.away().empty() && q.redo(l) && q.redo(l) && titles(q, l) == "" && q.undo(l));
        // A playlist, with entries read later in what can be undone in it
        q.remove(l);
        const auto removed = q.unused(1, none);
        CHECK(removed.size() == 3); // it, and the orders before and after
        for (const uint64_t key : removed) { stored.erase(key); q.left(key, q.leave(key) && false); } // not stored after all
        CHECK(q.away().empty() && q.restore() == l && titles(q, l) == "dcba");
        q.remove(l);
        store(q.unused(1, none)[0]);
        CHECK(q.restore() == l && titles(q, l) == "dcba" && q.undo(l) && titles(q, l) == "abcd");
        // Needed while it is written
        q.insert(m, 0, letters("x"));
        q.remove(m);
        const uint64_t last = q.unused(1, none)[0];
        CHECK(q.leave(last));
        q.moved({{letters("x")[0]->path, "/new/x"}});
        CHECK(q.restore() == m && !q.left(last, true) && q.find(m)->items.at(0).track->path == "/new/x");
        // The library has its tracks in any case
        Track own = *letters("y")[0];
        own.added = 1;
        const auto n = q.create("N");
        q.insert(n, 0, {std::make_shared<const Track>(own)});
        const auto before = q.unused(1, none).size();
        q.remove(n);
        CHECK(q.unused(1, none).size() == before);
    }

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

    { // Any edits are taken back and done again exactly, also when entries are read in between; and playback goes on from the right place
        std::mt19937 random(7);
        const auto any = [&](size_t n) { return size_t(random() % n); };
        for (int round = 0; round < 60; ++round) {
            Playlists q{uint32_t(round)};
            const auto l = q.create("L");
            q.insert(l, 0, letters("abcdefghijklmnop"));
            q.play(l, any(16));
            const auto ids = [&] { std::vector<uint64_t> out; for (auto& i : q.find(l)->items) out.push_back(i.id); return out; };
            std::vector<std::vector<uint64_t>> states{ids()};
            const auto check = [&](const std::vector<uint64_t>& was, size_t playing) { // the entry before the one that played, of those still there
                const auto now = ids();
                const auto c = q.choose(true);
                if (playing == SIZE_MAX || std::count(now.begin(), now.end(), was[playing])) return true;
                size_t next = 0;
                for (size_t i = playing; i-- > 0;) if (const auto at = std::find(now.begin(), now.end(), was[i]); at != now.end()) { next = size_t(at - now.begin()) + 1; break; }
                return next < now.size() ? c.item == now[next] : !c.track;
            };
            for (int i = 0; i < 30; ++i) {
                const size_t n = q.find(l)->items.size();
                std::vector<size_t> which;
                for (size_t k = 0; n && k < 1 + any(4); ++k) which.push_back(any(n));
                const size_t playing = q.playing().index;
                const auto was = ids();
                std::vector<uint64_t> wanted = was;
                switch (any(5)) {
                case 0: { const size_t at = any(n + 2); q.insert(l, at, letters("XY")); wanted = ids(); wanted.erase(wanted.begin() + long(std::min(at, n)), wanted.begin() + long(std::min(at, n)) + 2); CHECK(wanted == was); wanted = ids(); break; }
                case 1: for (size_t k = n; k-- > 0;) if (std::count(which.begin(), which.end(), k)) wanted.erase(wanted.begin() + long(k)); q.erase(l, which); break;
                case 2: {
                    const size_t before = any(n + 1);
                    std::vector<uint64_t> head, moved, tail;
                    for (size_t k = 0; k < n; ++k) (std::count(which.begin(), which.end(), k) ? moved : k < before ? head : tail).push_back(was[k]);
                    for (auto* part : {&moved, &tail}) head.insert(head.end(), part->begin(), part->end());
                    q.moveItems(l, which, before);
                    if (n) wanted = head;
                    break;
                }
                case 3: q.reverse(l); std::reverse(wanted.begin(), wanted.end()); break;
                default: q.shuffle(l, which); wanted = ids(); break;
                }
                CHECK(ids() == wanted && check(was, playing));
                if (ids() != states.back()) states.push_back(ids());
            }
            const auto distinct = [&](auto step) { std::vector<std::vector<uint64_t>> out{ids()}; while (step()) if (ids() != out.back()) out.push_back(ids()); return out; };
            auto back = distinct([&] { return q.undo(l); });
            CHECK(back.back().empty() && back.size() == states.size() + 1);
            std::reverse(back.begin(), back.end());
            CHECK(std::equal(states.begin(), states.end(), back.begin() + 1));
            CHECK(distinct([&] { return q.redo(l); }) == back);
            // One that was not read yet becomes two, and another none, in every state
            const auto items = q.find(l)->items;
            if (items.size() < 2) continue;
            const TrackRef two = items[0].track, none = items[1].track;
            const uint64_t id = items[0].id, gone = items[1].id;
            q.fill({{two.get(), {track("1"), track("2")}}, {none.get(), {}}});
            uint64_t second = 0;
            for (size_t i = 0; i + 1 < q.find(l)->items.size(); ++i) if (q.find(l)->items[i].id == id) second = q.find(l)->items[i + 1].id;
            for (auto& state : back) {
                std::vector<uint64_t> out;
                for (const uint64_t i : state) if (i != gone) { out.push_back(i); if (i == id) out.push_back(second); }
                state = out;
            }
            back.erase(std::unique(back.begin(), back.end()), back.end());
            auto again = distinct([&] { return q.undo(l); });
            std::reverse(again.begin(), again.end());
            CHECK(again == back && distinct([&] { return q.redo(l); }) == back);
        }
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

        // Tags that were changed: also in what is kept elsewhere, which then is the same track
        Track again = *q.find(l)->items[0].track;
        again.tags.emplace_back("mood", "m");
        TrackRef playing = q.find(l)->items[0].track;
        const TrackRef other = kept;
        q.update({again}, {&playing, &kept, &none});
        CHECK(playing->has("mood") && playing == q.find(l)->items[0].track && kept == other && !none);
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
    CHECK(t.size() == 3 && t[0].path == "http://a.b/r/one.mp3" && t[0].values("title")[0] == "One" && t[1].path == "http://a.b/two" && t[2].path == "https://c.d/x");
    std::ofstream(d + "/b.m3u") << "HTTP://Host/X\nICY://host:80/\nFILE:///a%20b.mp3\n";
    t = readPlaylistFile(d + "/b.m3u");
    CHECK(t.size() == 3 && t[0].path == "http://Host/X" && t[1].path == "http://host:80/" && t[2].path == "/a b.mp3");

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

// Playlists as the format's description has them, see fpl.cpp
struct Fpl {
    std::string texts, tracks;
    uint32_t count = 0;
    static std::string number(uint64_t v, int bytes = 4) { std::string s; for (int i = 0; i < bytes; ++i) s += char(v >> 8 * i); return s; }
    uint32_t text(const std::string& s) { const size_t at = texts.size(); texts += s + '\0'; return uint32_t(at); }
    using Tags = std::vector<std::pair<std::string, std::vector<std::string>>>;
    void add(const std::string& path, uint32_t subsong = 0) { tracks += number(0) + number(text(path)) + number(subsong); ++count; }
    void add(const std::string& path, uint32_t subsong, double length, int64_t size, const Tags& tags, const Tags& info = {}, uint32_t flags = 1) {
        uint64_t bits;
        std::memcpy(&bits, &length, 8);
        tracks += number(flags) + number(text(path)) + number(subsong) + number(uint64_t(size), 8) + number(0, 8) + number(bits, 8) + std::string(16, '\1');
        std::string names, values, facts;
        uint32_t n = 0;
        for (auto& [name, all] : tags) {
            names += number(n) + number(text(name));
            for (auto& v : all) { values += number(text(v)); ++n; }
        }
        names += number(n);
        for (auto& [name, all] : info) facts += number(text(name)) + number(text(all[0]));
        const std::string words = number(tags.size()) + number(info.size()) + number((names.size() + values.size()) / 4) + names + values + facts;
        tracks += number(words.size() / 4) + words + std::string(flags & 4 ? 64 : 0, '\2');
        ++count;
    }
    std::string file() const { return "\xE1\xA0\x9C\x91\xF8\x3C\x77\x42\x85\x2C\x3B\xCC\x14\x01\xD3\xF2" + number(texts.size()) + texts + number(count) + tracks; }
};

static void fpl() {
    Fpl f;
    f.add("file://C:\\M\\100% %20.flac", 2, 61.5, 5000, {{"Title", {"One"}}, {"ARTIST", {"A", "B"}}, {"comment", {"c", "c"}}, {"empty", {}}, {"cuesheet", {"x"}}}, {{"codec", {"FLAC"}}});
    f.add("http://host/live", 0, -1, -1, {{"title", {"Radio"}}}, {}, 0x55);
    f.add("file:///home/x/a.mp3");
    f.add("file://nas\\m\\b.mp3", 0, std::nan(""), -1, {});
    f.add("");
    const std::string all = f.file();
    const auto t = parseFpl(all);
    CHECK(t.size() == 4 && t[0].path == "C:\\M\\100% %20.flac" && t[0].subsong() == 2 && t[0].length == 61.5 && t[0].size == 5000);
    CHECK(t[0].tags.list() == (Fields::List{{"title", "One"}, {"artist", "A"}, {"artist", "B"}, {"comment", "c"}}) && t[0].information("codec") == "FLAC");
    CHECK(t[1].path == "http://host/live" && t[1].length == 0 && t[1].size == -1 && t[1].values("title")[0] == "Radio");
    CHECK(t[2].path == "/home/x/a.mp3" && t[2].tags.empty() && t[3].path == "\\\\nas\\m\\b.mp3" && t[3].length == 0);
    // Cut off anywhere, or with anything changed, it is refused or read as something else, without harm
    for (size_t n = 0; n < all.size(); ++n) CHECK_THROWS(parseFpl(std::string_view(all).substr(0, n)), std::runtime_error);
    std::mt19937 random(1);
    for (int i = 0; i < 100000; ++i) {
        std::string bad = all;
        for (int n = 0; n <= i % 3; ++n) bad[16 + random() % (bad.size() - 16)] = char(i % 2 ? random() : 255);
        try { parseFpl(bad); } catch (const std::runtime_error&) {}
    }
    CHECK_THROWS(parseFpl("\x82\x68\xd0\xe3\x4b\x87\xe3\x43\x98\x25\x4e\x42\x02\x0a\xf5\x43 of 0.8"), std::runtime_error);
    char name[] = "/tmp/luvar-fpl-XXXXXX";
    CHECK(mkdtemp(name));
    const std::string file = name + "/a.FPL"s;
    std::ofstream(file, std::ios::binary) << all;
    CHECK(readPlaylistFile(file).size() == 4);
    std::ofstream(file, std::ios::binary) << "no";
    CHECK_THROWS(readPlaylistFile(file), std::runtime_error);
    std::ofstream(name + "/a.m3u"s) << "C:\\M\\x.mp3\nfile:///D:/M/a%20b.mp3\n";
    const auto m = readPlaylistFile(name + "/a.m3u"s);
    CHECK(m.size() == 2 && m[0].path == "C:\\M\\x.mp3" && m[1].path == "D:/M/a b.mp3");
    std::filesystem::remove_all(name);
}

static void movedFiles() {
    const auto track = [](const std::string& path, double length = 0, int64_t size = -1) { Track t; t.path = path; t.length = length; t.size = size; return t; };
    std::vector<Track> library = {track("/m/Ann/One/01 Song.flac", 100, 10), track("/m/Ann/Two/01 Song.flac", 200, 20), track("/m/Bob/CD1/a.mp3", 50, 5), track("/m/Cid/CD1/a.mp3", 50, 6),
                                  track("/m/Dan/One/01 song.flac", 100, 11), track("/m/new/unique.ogg", 70, 7)};
    std::set<std::string> files;
    int asked = 0;
    MovedFiles f(library, "/lists/mine", [&](const std::string& p) { ++asked; return files.count(p) > 0; });
    CHECK(f.find(track("C:\\Music\\ANN\\one\\01 SONG.flac")) == "/m/Ann/One/01 Song.flac");
    CHECK(f.find(track("C:\\Music\\X\\Two\\01 Song.flac", 200.4)) == "/m/Ann/Two/01 Song.flac");
    CHECK(f.find(track("C:\\Music\\X\\Two\\01 Song.flac", 300)).empty()); // another recording
    CHECK(f.find(track("C:\\X\\One\\01 Song.flac", 100)).empty() && f.find(track("C:\\X\\One\\01 Song.flac", 100, 11)) == "/m/Dan/One/01 song.flac");
    CHECK(f.find(track("\\\\nas\\CD1\\a.mp3")).empty() && f.find(track("/Users/x/Cid/CD1/a.mp3")) == "/m/Cid/CD1/a.mp3");
    CHECK(f.find(track("D:\\old\\unique.ogg")).empty() && f.find(track("D:\\old\\unique.ogg", 0, 7)) == "/m/new/unique.ogg");
    CHECK(f.find(track("")).empty() && f.find(track("C:\\")).empty());
    // Beside the playlist, and above it
    files = {"/lists/mine/Album/1.mp3", "/lists/mine/Album/2.mp3", "/lists/mine/z.mp3", "/music/Eve/3.mp3", "/y.mp3"};
    CHECK(f.find(track("E:\\All\\Album\\1.mp3")) == "/lists/mine/Album/1.mp3");
    asked = 0;
    CHECK(f.find(track("E:\\All\\Album\\2.mp3")) == "/lists/mine/Album/2.mp3" && asked == 1);
    CHECK(f.find(track("E:\\q\\z.mp3")) == "/lists/mine/z.mp3" && f.find(track("E:\\q\\y.mp3")).empty());
    CHECK(f.find(track("F:\\music\\Eve\\3.mp3")) == "/music/Eve/3.mp3");
    CHECK(f.find(track("G:\\gone\\1.mp3")).empty());
    asked = 0;
    for (int i = 0; i < 1000; ++i) f.find(track("G:\\gone\\n" + std::to_string(i) + ".mp3"));
    CHECK(asked == 0); // not a thousand questions to a slow disk

    // Which track of a file
    std::vector<Track> in(3, track("/m/x.sid", 0));
    std::vector<const Track*> all;
    for (uint32_t i = 0; i < 3; ++i) { in[i].setSubsong(i); in[i].length = 10 + 10 * i; in[i].tags = {{"title", "T" + std::to_string(i)}}; all.push_back(&in[i]); }
    Track want = track("C:\\x.sid");
    CHECK(choose(all, want) == all[0] && (want.setSubsong(1), choose(all, want) == all[1]) && (want.tags = {{"title", "T0"}}, choose(all, want) == all[0]));
    want.tags = {}; want.setSubsong(9);
    CHECK(!choose(all, want) && choose({all[2]}, want) == all[2]);
    for (uint32_t i = 0; i < 3; ++i) { in[i].setSubsong(0); in[i].setStart(i); in[i].setEnd(i + 1); in[i].tags = {{"tracknumber", "0" + std::to_string(i + 1)}}; in[i].length = 1; }
    want.setSubsong(3);
    CHECK(choose(all, want) == all[2] && (want.setSubsong(0), !choose(all, want)));
}

static void fields() {
    static_assert(sizeof(Packed) == sizeof(void*));
    static_assert(sizeof(Fields) == sizeof(void*));
    static_assert(sizeof(Path) == sizeof(void*));
    static_assert(sizeof(Track) <= 64);

    const Fields::List all = {{"artist", "A"}, {"artist", ""}, {"", "no name"}, {"", ""}, {"my own", "x"}, {"\x80 raw", "\xFF"}, {"\x01", "1"}, {"\x02", "2"}, {"\x03", "3"}, {"\x04", "4"}, {"title", "Caf\u00e9"}};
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
    CHECK(Packer().path(std::string("a\0b", 3)).str() == "a" && Packer().path(std::string("\0x", 2)).empty());

    // Compact (<64 KB) and large (>64 KB escape header) Path and Fields
    {
        const std::string bigDir = "/" + std::string(70000, 'd') + "/track.flac";
        const std::string bigFile = std::string(70000, 'f');
        CHECK(Path(bigDir) == bigDir && Path(bigFile) == bigFile);
        const Fields::List bigCommon = {{"comment", std::string(70000, 'c')}, {"album", "Huge"}, {"title", "One"}};
        const Fields::List bigOwn = {{"album", "Normal"}, {"lyrics", std::string(70000, 'l')}};
        CHECK(Fields(bigCommon).list() == bigCommon && Fields(bigOwn).list() == bigOwn);

        // Large block where both selfOffset and commonOffset exceed 0xFFFF, while kRef still targets <0xFFFF safely
        Packer large(160 * 1024);
        const Fields first = large.fields(Fields(Fields::List{{"album", "Shared Album Name"}, {"title", "First"}}).pack());
        const Path hugePath = large.path(bigDir);
        const Fields after = large.fields(Fields(Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"title", "After"}}).pack());
        const Fields after2 = large.fields(Fields(Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"title", "After 2"}}).pack());
        const Fields after3 = large.fields(Fields(Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"date", "2025"}, {"title", "After 3"}}).pack());
        CHECK(first.list() == (Fields::List{{"album", "Shared Album Name"}, {"title", "First"}}));
        CHECK(hugePath == bigDir);
        CHECK(after.list() == (Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"title", "After"}}));
        CHECK(after2.list() == (Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"title", "After 2"}}));
        CHECK(after3.list() == (Fields::List{{"album", "Shared Album Name"}, {"artist", "Later Artist"}, {"date", "2025"}, {"title", "After 3"}}));
        const auto valuePtr = [](const Fields& fs, std::string_view key) -> const char* {
            for (auto& [k, v] : fs) if (k == key) return v.data();
            return nullptr;
        };
        CHECK(valuePtr(first, "album") == valuePtr(after, "album"));       // kRef from >=0xFFFF into <0xFFFF
        CHECK(valuePtr(first, "album") == valuePtr(after3, "album"));      // kRef from >=0xFFFF into <0xFFFF
        CHECK(valuePtr(after, "artist") == valuePtr(after2, "artist"));    // common_ hit with commonOffset >= 0xFFFF
        CHECK(valuePtr(after, "artist") != valuePtr(after3, "artist"));    // >=0xFFFF field is not put in 16-bit fieldPool_
    }

    // New Navidrome & movement tags, and per-track Navidrome tags keeping album common intact
    {
        const Fields::List nav = {
            {"album", "Subsonic Album"}, {"year", "9"}, {"navidrome_starred", "1"}, {"navidrome_rating", "5"},
            {"navidrome_play_count", "42"}, {"navidrome_last_played", "2026-01-01"},
            {"movementname", "Allegro"}, {"movementnumber", "1"}, {"movementtotal", "4"}, {"title", "Track 1"}};
        const Fields::List nav2 = {
            {"album", "Subsonic Album"}, {"year", "9"}, {"navidrome_starred", "1"}, {"navidrome_rating", "3"},
            {"navidrome_play_count", "7"}, {"navidrome_last_played", "2026-02-02"},
            {"movementname", "Allegro"}, {"movementnumber", "1"}, {"movementtotal", "4"}, {"title", "Track 2"}};
        Packer p;
        const Fields a = p.fields(Fields(nav).pack()), b = p.fields(Fields(nav2).pack());
        CHECK(a.list() == nav && b.list() == nav2);
        const auto valuePtr = [](const Fields& fs, std::string_view key) -> const char* {
            for (auto& [k, v] : fs) if (k == key) return v.data();
            return nullptr;
        };
        // "year"="9" is 3 bytes encoded (not kRef-interned), so identical pointer proves album common was shared
        CHECK(valuePtr(a, "year") != nullptr && valuePtr(a, "year") == valuePtr(b, "year"));
    }

    // Compilation album packing: varying artist still interns shared common fields via kRef and saves space
    {
        std::vector<Fields::List> expected;
        std::vector<Fields> packed;
        // 20 tracks * ~220 bytes of shared metadata = ~4400 bytes naively, fits comfortably in a single 2500-byte block via kRef
        Packer p(2500);
        for (int i = 0; i < 20; ++i) {
            Fields::List l = {
                {"artist", "Guest Artist " + std::to_string(i)},
                {"album", "Ultimate Compilation Vol. 1"},
                {"album artist", "Various Artists"},
                {"date", "2024-06-15"},
                {"genre", "Electronic"},
                {"genre", "Electronic"}, // duplicate within the same track
                {"compilation", "1"},
                {"replaygain_album_gain", "-7.85 dB"},
                {"replaygain_album_peak", "0.987654"},
                {"musicbrainz_albumid", "12345678-1234-1234-1234-1234567890ab"},
                {"custom_tag", "Repeated Custom Value"},
                {"title", "Track " + std::to_string(i)}};
            packed.push_back(p.fields(Fields(l).pack()));
            expected.push_back(std::move(l));
        }
        const auto valuePtr = [](const Fields& fs, std::string_view key) -> const char* {
            for (auto& [k, v] : fs) if (k == key) return v.data();
            return nullptr;
        };
        for (size_t i = 0; i < packed.size(); ++i) CHECK(packed[i].list() == expected[i]);
        // First and last tracks share the exact same in-block bytes (all 20 fit in one 2500-byte block via kRef)
        for (const char* key : {"album", "album artist", "date", "genre", "replaygain_album_gain", "replaygain_album_peak", "musicbrainz_albumid", "custom_tag"})
            CHECK(valuePtr(packed.front(), key) != nullptr && valuePtr(packed.front(), key) == valuePtr(packed.back(), key));
    }

    // Identical Fields (like CBR Track::info) and Paths share the exact same entry via whole_ dedup with safe refcounting
    {
        const Fields::List info = {{"codec", "MP3"}, {"samplerate", "44100"}, {"channels", "2"}, {"bitrate", "320"}, {"rating", "5"}};
        std::vector<Fields> infos;
        std::vector<Path> sheets;
        {
            Packer p;
            const std::string raw = Fields(info).pack();
            for (int i = 0; i < 10; ++i) {
                infos.push_back(p.fields(raw));
                sheets.push_back(p.path("/music/Album/Album.cue"));
            }
        }
        const auto valuePtr = [](const Fields& fs, std::string_view key) -> const char* {
            for (auto& [k, v] : fs) if (k == key) return v.data();
            return nullptr;
        };
        // "rating"="5" is 3 bytes encoded (never kRef-interned), so identical pointer proves whole_ dedup
        for (size_t i = 1; i < infos.size(); ++i) {
            CHECK(infos[i] == infos[0] && valuePtr(infos[i], "rating") == valuePtr(infos[0], "rating"));
            CHECK(sheets[i] == sheets[0]);
        }
        const Fields survivor = infos.back();
        const Path sheetSurvivor = sheets.back();
        infos.clear();
        sheets.clear();
        CHECK(survivor.list() == info && sheetSurvivor == "/music/Album/Album.cue");
    }

    // string_view lifetime returned by Track::information() outlives Fields::Iterator (including kRef-interned fields)
    {
        std::vector<Track> tracks(3);
        {
            Packer p;
            tracks[0].info = p.fields(Fields({{"codec", "FLAC"}, {"samplerate", "44100"}, {"channels", "2"}, {"bitrate", "900"}, {"custom_encoder", "libFLAC 1.4.3"}}).pack());
            tracks[1].info = p.fields(Fields({{"codec", "FLAC"}, {"samplerate", "48000"}, {"channels", "2"}, {"bitrate", "950"}, {"custom_encoder", "libFLAC 1.4.3"}}).pack());
            tracks[2].info = p.fields(Fields({{"codec", "FLAC"}, {"samplerate", "96000"}, {"channels", "2"}, {"bitrate", "950"}, {"custom_encoder", "libFLAC 1.4.3"}}).pack());
        }
        tracks[0] = Track{};
        tracks[1] = Track{};
        std::optional<std::string_view> codec, encoder, rate;
        {
            codec = tracks[2].information("codec");
            encoder = tracks[2].information("custom_encoder");
            rate = tracks[2].information("samplerate");
        }
        CHECK(codec && *codec == "FLAC" && encoder && *encoder == "libFLAC 1.4.3" && rate && *rate == "96000");
    }

    // Track::detached() preserves all fields and does not share the library block
    {
        Track orig;
        {
            Packer p;
            orig.path = p.path("/music/Band/Album/01.flac");
            orig.setSheet(p.path("/music/Band/Album/Album.cue"));
            orig.setSubsong(2);
            orig.setStart(12.5);
            orig.setEnd(245.75);
            orig.tags = p.fields(Fields({{"artist", "Band"}, {"album", "Album"}, {"title", "Song"}}).pack());
            orig.info = p.fields(Fields({{"codec", "FLAC"}, {"samplerate", "44100"}, {"channels", "2"}}).pack());
            orig.length = 233.25;
            orig.size = 12345678;
            orig.modified = 1700000001;
            orig.added = 1700000099;
        }
        const Track shallow = orig;
        const Track det = orig.detached();
        CHECK(det.path == orig.path && det.sheet() == orig.sheet() && det.subsong() == orig.subsong() && det.start() == orig.start() && det.end() == orig.end());
        CHECK(det.tags == orig.tags && det.info == orig.info && det.length == orig.length && det.size == orig.size && det.modified == orig.modified && det.added == orig.added);
        CHECK(shallow.information("codec")->data() == orig.information("codec")->data());
        CHECK(det.information("codec")->data() != orig.information("codec")->data());
        CHECK(det.tags.begin()->second.data() != orig.tags.begin()->second.data());
        { // Many at once keep once what they have in common
            Packer p;
            const Track a = orig.detached(p), b = orig.detached(p);
            CHECK(a.tags == orig.tags && a.path == orig.path && a.sheet() == orig.sheet() && a.information("codec")->data() == b.information("codec")->data() && a.information("codec")->data() != orig.information("codec")->data());
        }
        orig = Track{};
        CHECK(det.path == "/music/Band/Album/01.flac" && det.sheet() == "/music/Band/Album/Album.cue" && det.information("codec") == "FLAC" && det.values("title") == (std::vector<std::string>{"Song"}));
        const Track emptyDet = Track{}.detached();
        CHECK(emptyDet.path.empty() && emptyDet.sheet().empty() && emptyDet.tags.empty() && emptyDet.info.empty());
        // Copy-on-write on PartPtr: mutating a copy leaves original untouched, clearing all fields frees Part
        Track cue;
        cue.setSheet("/a.cue");
        cue.setStart(1.5);
        cue.setEnd(5.5);
        cue.setSubsong(1);
        Track cueCopy = cue;
        cueCopy.setStart(2.5);
        cueCopy.setSheet("");
        CHECK(cue.sheet() == "/a.cue" && cue.start() == 1.5 && cue.end() == 5.5 && cue.subsong() == 1);
        CHECK(cueCopy.sheet().empty() && cueCopy.start() == 2.5 && cueCopy.end() == 5.5 && cueCopy.subsong() == 1);
        cueCopy.setStart(0);
        cueCopy.setEnd(0);
        cueCopy.setSubsong(0);
        CHECK(!cueCopy.part_ && cueCopy.sheet().empty() && cueCopy.start() == 0 && cueCopy.end() == 0 && cueCopy.subsong() == 0);
    }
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

static void statisticsTest() {
    const auto track = [](const char* path, Fields::List tags) { Track t; t.path = path; t.tags = std::move(tags); return t; };
    const Track a = track("/m/a.flac", {{"artist", "A"}, {"album", "B"}, {"tracknumber", "03/12"}, {"title", "T"}});
    const Track same = track("/other/x.mp3", {{"title", "T"}, {"artist", "A"}, {"album", "B"}, {"tracknumber", "3"}, {"genre", "g"}});
    const Track bare = track("/m/01.wav", {{"title", "T"}}), bare2 = track("/n/01.wav", {{"title", "T"}});
    auto& s = statistics();
    s.load({});
    const auto show = [](const char* f, const Track& t) { return TitleFormat(f)(t); };
    CHECK(show("%play_count%[ %last_played%][ %rating%][ %rating_stars%]", a) == "0");
    CHECK(s.set(a, {}).empty() && s.set(a, {7, 86400, 2 * 86400, 4}).size() == 1 && s.set(a, {7, 86400, 2 * 86400, 4}).empty());
    CHECK(show("%play_count% %first_played% %last_played% %rating% %rating_stars%", same) == "7 1970-01-02 00:00:00 1970-01-03 00:00:00 4 \u2605\u2605\u2605\u2605\u2606");
    CHECK(show("[%rating%]", bare).empty() && show("%rating%", track("/r", {{"rating", "2"}})) == "2");
    const auto finds = [&](const char* q, const Track& t) { return Query(q).matches(t, 3 * 86400); };
    CHECK(finds("%play_count% GREATER 6", a) && !finds("%play_count% GREATER 7", a) && finds("%play_count% LESS 1", bare) && finds("%rating% IS 4", a));
    CHECK(finds("%last_played% DURING LAST 1 DAY", a) && !finds("%last_played% DURING LAST 1 HOUR", a) && finds("%last_played% MISSING", bare));
    // Without tags that tell them apart, they go by path, and with the file
    s.set(bare, {1, 1, 1, 0});
    CHECK(s.get(bare2).empty() && s.get(bare).plays == 1);
    CHECK(s.moved({{"/m/01.wav", "/n/01.wav"}, {"/m/a.flac", "/z"}}).size() == 2 && s.get(bare).empty() && s.get(bare2).plays == 1 && s.get(a).plays == 7);
    s.set(bare, {5, 1, 1, 0});
    s.moved({{"/m/01.wav", "/n/01.wav"}, {"/n/01.wav", "/m/01.wav"}});
    CHECK(s.get(bare).plays == 1 && s.get(bare2).plays == 5);
    // New tags
    Track renamed = a;
    renamed.tags = {{"artist", "A"}, {"title", "New"}};
    CHECK(s.retagged(a, renamed).size() == 1 && s.get(renamed).plays == 7 && s.get(a).plays == 7 && s.retagged(bare, renamed).empty() && s.get(renamed).plays == 7);
    CHECK(s.set(a, {}).begin()->second.empty() && s.get(same).empty());
    CHECK(usesStatistics("%Rating% IS 5") && usesStatistics("$if(%last_played%,a)") && !usesStatistics("%artist% - %title%"));
    s.load({});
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
    else if (t == "fpl") fpl();
    else if (t == "moved_files") movedFiles();
    else if (t == "file_names") fileNames();
    else if (t == "fields") fields();
    else if (t == "statistics") statisticsTest();
    else return 2;
    return g_failed;
}
