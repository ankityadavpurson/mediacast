#include "../src/dlna.h"
#include "../src/mediaserver.h"
#include "../src/qr.h"
#include "../src/remote.h"
#include "../src/settings.h"
#include "../src/update.h"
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

    auto ip = [](const char* s) { in_addr a; inet_pton(AF_INET, s, &a); return a; };
    CHECK(isHomeAddress(ip("192.168.1.9")) && isHomeAddress(ip("172.31.0.1")) && isHomeAddress(ip("127.0.0.1")));
    CHECK(!isHomeAddress(ip("8.8.8.8")) && !isHomeAddress(ip("172.32.0.1")) && !isHomeAddress(ip("100.64.0.1")));
    CHECK(isAddressHost("192.168.1.6:8180") && isAddressHost("localhost:8180") && !isAddressHost("evil.example:8180") && !isAddressHost(""));
    CHECK(isLocalPath(L"X:\\a") && !isLocalPath(L"\\\\srv\\share\\a") && !isLocalPath(L"\\\\?\\C:\\a") && !isLocalPath(L"X:"));
    auto form = parseForm("a=cast&t=X%3A%5CTom+%26+J%C3%A9%25.mp4&v=&bad=%zz");
    CHECK(form["a"] == "cast" && form["t"] == "X:\\Tom & J\xC3\xA9%.mp4" && form["v"] == "" && form["bad"] == "%zz");
    CHECK(jsonText(std::string("a\"\\\n")) == "\"a\\\"\\\\\\u000a\"");

    CHECK(qrCode("http://192.168.100.100:8189/#123456").size() == 29 && qrCode(std::string(42, 'x')).size() == 29 && qrCode(std::string(43, 'x')).empty());

    CHECK(versionInTag("https://github.com/o/r/releases/tag/v1.10.0") == "1.10.0");
    for (auto v : {"https://github.com/o/r/releases", "/releases/tag/v1.2", "/releases/tag/v1.2.3-rc1", "/releases/tag/v1.2.3.4", "/releases/tag/v1..3", "/releases/tag/v", "/releases/tag/v1.2.99999999999", ""}) CHECK(versionInTag(v).empty());
    CHECK(isNewer("1.10.0", "1.9.9") && isNewer("2.0.0", "1.99.99") && !isNewer("1.0.0", "1.0.0") && !isNewer("1.9.0", "1.10.0") && !isNewer("", "1.0.0"));

    Settings a, b;
    a.checkUpdates = false; a.skipUpdate = "1.2.3";
    a.remote = {true, "012345", {std::string(32, 'a'), std::string(32, 'b')}};
    std::wstring hindi = L"X:\\\x092B\x093F\x0932\x094D\x092E = 1.mkv", f = exeDir() + L"\\unit-test.ini";
    a.lastDir = L"X:\\a=b"; a.theme = "light"; a.selected = "uuid:2"; a.tvs = {{"uuid:1", "Jio", "http://1/d.xml", "http://x/media?t=1", hindi, false}, {"uuid:2", "Bed\troom", "http://2/d.xml"}}; a.showRemaining = a.showNerd = a.trayHint = true; a.x = -5; a.y = 6; a.w = 700; a.h = 800;
    a.remember(hindi, 600, 6000);
    a.remember(L"short", 30, 6000);
    a.remember(L"done", 5900, 6000);
    CHECK(a.resume.size() == 1 && a.save(f));
    b.load(f);
    DeleteFileW(f.c_str());
    CHECK(b.selected == "uuid:2" && b.tvs.size() == 2 && b.tv("uuid:1")->lastTarget == hindi && !b.tv("uuid:1")->autoNext && b.tv("uuid:2")->name == "Bed room" && b.tv("uuid:2")->autoNext && !b.tv("x") && b.showRemaining && b.showNerd && b.trayHint && b.theme == "light" && b.remote.on && b.remote.pin == "012345" && b.remote.sessions == a.remote.sessions && !b.checkUpdates && b.skipUpdate == "1.2.3");
    CHECK(b.lastDir == a.lastDir && b.x == -5 && b.h == 800 && b.resume.count(hindi) && b.resume[hindi].pos == 600);
    {   // settings written before several TVs were supported
        FILE* o = _wfopen(f.c_str(), L"wb");
        fputs("box_location=http://1/d.xml\nbox_name=Jio\nlast_url=u\nlast_target=X:\\a.mp4\nauto_next=0\n", o);
        fclose(o);
        Settings old;
        old.load(f);
        DeleteFileW(f.c_str());
        CHECK(old.tvs.size() == 1 && old.tvs[0].location == "http://1/d.xml" && old.tvs[0].lastTarget == L"X:\\a.mp4" && !old.tvs[0].autoNext && old.checkUpdates);
    }
    puts(bad ? "FAILED" : "all unit checks passed");
    return bad != 0;
}
