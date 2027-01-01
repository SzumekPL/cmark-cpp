#ifdef _WIN32
#include <windows.h> // without NOMINMAX on purpose: its min/max macros must not break cmark.hpp
#endif
#include <cmark.hpp>

int main()
{
    auto document = cmark::parse("# Hello\n");
    if (!document || !document->firstChild().setHeadingLevel(2))
        return 1;
    const auto html = document->toHtml();
    return html && *html == "<h2>Hello</h2>\n" ? 0 : 1;
}
