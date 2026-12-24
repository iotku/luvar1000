#include "check.h"
#include "core/query.h"
#include "core/text.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <random>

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

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string t = argv[1];
    setenv("TZ", "UTC", 1);
    tzset();
    if (t == "text") text();
    else if (t == "titleformat") titleformat();
    else if (t == "query") query();
    else return 2;
    return g_failed;
}
