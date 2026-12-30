#include "../src/dlna.h"
#include "../src/mediaserver.h"
#include "../src/settings.h"
#include "../src/util.h"
#include <cstdio>
static int bad = 0;
#define CHECK(x) do { if (!(x)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

int main() {
    unsigned long long s, e;
    CHECK(parseRange("", 100, s, e) == RangeKind::Full && s == 0 && e == 99);
    CHECK(parseRange("bytes=0-", 100, s, e) == RangeKind::Partial && s == 0 && e == 99);
    CHECK(parseRange("bytes=10-19", 100, s, e) == RangeKind::Partial && s == 10 && e == 19);
    CHECK(parseRange("bytes=90-500", 100, s, e) == RangeKind::Partial && e == 99);
    CHECK(parseRange("bytes=-10", 100, s, e) == RangeKind::Partial && s == 90 && e == 99);
    CHECK(parseRange("bytes=-500", 100, s, e) == RangeKind::Partial && s == 0);
    CHECK(parseRange("bytes=100-", 100, s, e) == RangeKind::Invalid);
    CHECK(parseRange("bytes=0-", 0, s, e) == RangeKind::Invalid);
    CHECK(parseRange("bytes=5000000000-", 6000000000ull, s, e) == RangeKind::Partial && s == 5000000000ull);
    CHECK(parseRange("bytes=a-b", 100, s, e) == RangeKind::Full);
    CHECK(parseRange("bytes=99999999999999999999999-", 100, s, e) == RangeKind::Full);

    CHECK(parseHms("01:33:03") == 5583 && parseHms("01:47:21.000") == 6441 && parseHms("NOT_IMPLEMENTED") == 0);
    CHECK(toHms(5583) == "01:33:03" && clockText(65) == L"01:05" && clockText(5583) == L"1:33:03");
    std::string nasty = "Tom & \"Jerry\" <'x'>";
    CHECK(xmlUnescape(xmlEscape(nasty)) == nasty);
    CHECK(xmlUnescape("&amp;lt;") == "&lt;");
    CHECK(xmlTag("<a><u:B x='1'> hi </u:B></a>", "B") == "hi" && xmlTag("<B/>", "B") == "" && xmlTag("<Bc>1</Bc>", "B") == "");
    CHECK(cleanTarget(L"  \"C:\\a b.mp4\" ") == L"C:\\a b.mp4" && cleanTarget(L" \" ") == L"" && cleanTarget(L"C:\\dogs'") == L"C:\\dogs'");
    CHECK(parentDir(L"C:\\a\\b") == L"C:\\a" && parentDir(L"C:\\a") == L"C:\\" && parentDir(L"C:\\") == L"" && parentDir(L"\\\\srv\\share") == L"");
    CHECK(fullPath(L"C:/a/b c.mp4") == L"C:\\a\\b c.mp4");
    CHECK(isUrl(L"HTTPS://x") && !isUrl(L"C:\\x"));
    CHECK(mimeFor(L"x.MKV") && !mimeFor(L"x.txt"));

    auto d = parseDescription("http://1.2.3.4:2870/d.xml",
        "<root><device><friendlyName>Jio &amp; Co</friendlyName><serviceList>"
        "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType><controlURL>/A/c</controlURL></service>"
        "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType><controlURL>R/c</controlURL></service>"
        "</serviceList></device></root>");
    CHECK(d && d->name == "Jio & Co" && d->host == "1.2.3.4" && d->avtUrl == "http://1.2.3.4:2870/A/c" && d->rcUrl == "http://1.2.3.4:2870/R/c");

    Settings a, b;
    std::wstring hindi = L"X:\\\x092B\x093F\x0932\x094D\x092E = 1.mkv", f = exeDir() + L"\\unit-test.ini";
    a.lastDir = L"X:\\a=b"; a.autoNext = false; a.x = -5; a.y = 6; a.w = 700; a.h = 800;
    a.remember(hindi, 600, 6000);
    a.remember(L"short", 30, 6000);
    a.remember(L"done", 5900, 6000);
    CHECK(a.resume.size() == 1 && a.save(f));
    b.load(f);
    DeleteFileW(f.c_str());
    CHECK(b.lastDir == a.lastDir && !b.autoNext && b.x == -5 && b.h == 800 && b.resume.count(hindi) && b.resume[hindi].pos == 600);
    puts(bad ? "FAILED" : "all unit checks passed");
    return bad != 0;
}
