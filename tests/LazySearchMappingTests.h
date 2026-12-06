#pragma once

void VerifyUnsupportedSearchMappings() {
    // Windows combines each ISCII A1 E9 pair into one UTF-16 unit without a lead-byte table.
    Require(IsValidCodePage(57002) != FALSE);
    CPINFO info{};
    Require(GetCPInfo(57002, &info) != FALSE && info.LeadByte[0] == 0);
    const std::string bytes = "\xA1\xE9\xA1\xE9\xA1\xE9\xA1\xE9";
    wchar_t wide[8]{};
    Require(MultiByteToWideChar(57002, 0, bytes.data(), static_cast<int>(bytes.size()), wide, 8) == 4);
    Require(std::wstring_view(wide, 4) == L"\u0950\u0950\u0950\u0950");
    auto document = large::Document::FromUtf8(std::make_shared<const std::string>(""));
    document->Replace(0, 0, bytes);
    for (unsigned page = 57002; page <= 57011; ++page) {
        if (!IsValidCodePage(page)) continue;
        for (bool regex : {true, false}) {
            for (bool matchCase : {false, true}) {
                large::Search search(document->Capture(), files::FromCodePage(page), {L"absent", regex, matchCase});
                // Decode-only consumers such as extended-selection Copy do not need an offset map.
                if (page == 57002) Require(search.Utf8(0, bytes.size()) == files::ToUtf8(std::wstring(wide, 4)));
                // Retry both directions on the same object, after earlier failures.
                for (int attempt = 0; attempt < 4; ++attempt) {
                    bool rejected = false;
                    try {
                        if (attempt < 2)
                            (void)search.Next(attempt ? document->Size() : 0, attempt ? 0 : document->Size(),
                                              attempt != 0);
                        else if (attempt == 2) {
                            large::HitArchive hits;
                            search.Enumerate(0, document->Size(), hits);
                        } else
                            (void)search.Advance(0);
                    } catch (const std::runtime_error& error) {
                        rejected = std::string_view(error.what()) == "Unsupported code-page mapping in search input.";
                    }
                    Require(rejected);
                }
            }
        }
    }
}
