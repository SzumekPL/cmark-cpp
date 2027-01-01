#undef NDEBUG // keep asserts in Release builds
#include <cmark.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#include <cstdlib>
#endif

// The wrapper must give the same tree and the same bytes from every renderer as the raw C API, called here directly.
// The HTML of the specification's examples is the independent check of both.
// Deliberate differences (fixes), each asserted below:
//  1. Text that is not UTF-8 always becomes U+FFFD (CMARK_OPT_VALIDATE_UTF8). Without it C passes such bytes on to HTML,
//     and its man, LaTeX and CommonMark renderers drop the rest of the text.
//  2. Positions are always counted right (CMARK_OPT_SOURCEPOS also when parsing). Without it C miscounts the inlines after
//     a code span or HTML tag that has line ends in it.
//  3. Pieces: an empty piece changes nothing. C reads its first byte, and forgets that a CR came before it. The byte order
//     mark is dropped also when it is cut, and only at the start: C also drops one that starts a later piece of line 1.
//  4. An unfinished Parser frees all its memory. C's cmark_parser_free leaks the tree and the open block.
//  5. Over 256 MiB of input, and output that could be over 1 GiB, is an error. C calls abort() when a buffer
//     has to grow over 1 GiB.
//  6. A text to set with a NUL (C cuts it) or not in UTF-8 (C cuts it later, see 1) is refused.
//  7. insert_before(n, n) makes a loop in C, and replace(n, n) a broken tree; the wrapper has no way to say that.
//  8. toCommonMark() of an Item without its List, or of its child, is an error. C reads through a NULL pointer.
//  9. The first number of a list over 999999999 is refused: C overflows an int when it numbers the items.
// 10. SOFTBREAKS as spaces and as hard breaks at the same time cannot be said. Custom nodes cannot be made.

using cmark::Node;
using cmark::NodeType;
using cmark::OwnedNode;
using cmark::SoftBreaks;

namespace {

int documents = 0, renders = 0, refused = 0;

constexpr int kParse = CMARK_OPT_VALIDATE_UTF8 | CMARK_OPT_SOURCEPOS; // what the wrapper always asks for (fixes 1, 2)

std::string take(char* s)
{
    assert(s);
    std::string r = s;
    cmark_get_default_mem_allocator()->free(s);
    return r;
}

struct CTree {
    cmark_node* root;
    explicit CTree(std::string_view s, int options = kParse) : root(cmark_parse_document(s.data(), s.size(), options)) {}
    explicit CTree(cmark_node* n) : root(n) {}
    CTree(const CTree&) = delete;
    CTree& operator=(const CTree&) = delete;
    ~CTree() { cmark_node_free(root); }
};

template <class T>
bool failsWith(const cmark::Result<T>& r, std::errc e)
{
    ++refused;
    return !r && r.error().code == e && !r.error().message.empty();
}
template <class T>
bool invalid(const cmark::Result<T>& r)
{
    return failsWith(r, std::errc::invalid_argument);
}

bool same(std::optional<std::string_view> a, const char* c) { return c ? a && *a == c : !a; }

// Everything the wrapper can tell about a node, against the C getters on a node of another tree.
void compareNode(Node n, cmark_node* c)
{
    assert(int(n.type()) == int(cmark_node_get_type(c)));
    assert(same(n.literal(), cmark_node_get_literal(c)) && same(n.url(), cmark_node_get_url(c)) &&
           same(n.title(), cmark_node_get_title(c)) && same(n.fenceInfo(), cmark_node_get_fence_info(c)));
    assert(n.headingLevel().value_or(0) == cmark_node_get_heading_level(c));
    const auto list = n.list();
    assert(list.has_value() == (cmark_node_get_type(c) == CMARK_NODE_LIST));
    if (list) {
        assert(int(list->type) == int(cmark_node_get_list_type(c)) && list->tight == (cmark_node_get_list_tight(c) == 1));
        if (list->type == cmark::ListType::Ordered)
            assert(list->start == cmark_node_get_list_start(c) &&
                   int(list->delimiter) == int(cmark_node_get_list_delim(c)));
    }
    const auto p = n.position();
    if (p)
        assert(p->startLine == cmark_node_get_start_line(c) && p->startColumn == cmark_node_get_start_column(c) &&
               p->endLine == cmark_node_get_end_line(c) && p->endColumn == cmark_node_get_end_column(c));
    else
        assert(cmark_node_get_start_line(c) == 0 && cmark_node_get_start_column(c) == 0 &&
               cmark_node_get_end_line(c) == 0 && cmark_node_get_end_column(c) == 0); // nothing is hidden
}

// Parents first, as walk() gives them.
std::vector<cmark_node*> nodesOf(cmark_node* root)
{
    std::vector<cmark_node*> all;
    cmark_iter* it = cmark_iter_new(root);
    for (cmark_event_type e; (e = cmark_iter_next(it)) != CMARK_EVENT_DONE;)
        if (e == CMARK_EVENT_ENTER)
            all.push_back(cmark_iter_get_node(it));
    cmark_iter_free(it);
    return all;
}

void compareTree(Node root, cmark_node* c)
{
    cmark_iter* it = cmark_iter_new(c);
    auto walk = root.walk().begin();
    for (const auto& [node, entering] : root.events()) {
        const cmark_event_type ev = cmark_iter_next(it);
        assert(ev == (entering ? CMARK_EVENT_ENTER : CMARK_EVENT_EXIT));
        cmark_node* other = cmark_iter_get_node(it);
        if (!entering)
            continue;
        compareNode(node, other);
        assert(*walk++ == node);
        // The neighbours, each compared by its type and by the way back.
        assert(int(node.parent().type()) == int(cmark_node_get_type(cmark_node_parent(other))) &&
               int(node.next().type()) == int(cmark_node_get_type(cmark_node_next(other))) &&
               int(node.previous().type()) == int(cmark_node_get_type(cmark_node_previous(other))) &&
               int(node.firstChild().type()) == int(cmark_node_get_type(cmark_node_first_child(other))) &&
               int(node.lastChild().type()) == int(cmark_node_get_type(cmark_node_last_child(other))));
        assert(!node.next() || node.next().previous() == node);
        Node child = node.firstChild();
        for (Node n : node.children()) {
            assert(n == child && n.parent() == node);
            child = child.next();
        }
        assert(!child);
    }
    assert(cmark_iter_next(it) == CMARK_EVENT_DONE && walk == root.walk().end());
    cmark_iter_free(it);
}

void compareText(const cmark::Result<std::string>& ours, char* c, Node n, cmark::detail::Cost cost)
{
    const std::string raw = take(c);
    assert(ours && *ours == raw);
    assert(raw.size() <= cmark::detail::mostOutput(n, cost)); // fix 5: else C could call abort() after all
    ++renders;
}

// Every renderer with every option.
void compareRenders(Node n, cmark_node* c, std::initializer_list<int> widths = {0, 1, 20, 80})
{
    const std::pair<SoftBreaks, int> breaks[] = {
        {SoftBreaks::Keep, 0}, {SoftBreaks::Space, CMARK_OPT_NOBREAKS}, {SoftBreaks::HardBreak, CMARK_OPT_HARDBREAKS}};
    for (const bool positions : {false, true}) {
        const int pos = positions ? CMARK_OPT_SOURCEPOS : 0;
        compareText(n.toXml(cmark::XmlOptions{positions}), cmark_render_xml(c, pos), n, cmark::detail::xmlCost);
        for (const auto& [soft, flag] : breaks)
            for (const bool unsafe : {false, true})
                compareText(n.toHtml(cmark::HtmlOptions{unsafe, positions, soft}),
                            cmark_render_html(c, pos | flag | (unsafe ? CMARK_OPT_UNSAFE : 0)), n,
                            cmark::detail::htmlCost);
    }
    for (const auto& [soft, flag] : breaks)
        for (const int width : widths) {
            compareText(n.toMan(cmark::TextOptions{width, soft}), cmark_render_man(c, flag, width), n,
                        cmark::detail::manCost);
            compareText(n.toLatex(cmark::TextOptions{width, soft}), cmark_render_latex(c, flag, width), n,
                        cmark::detail::latexCost);
            for (const bool smart : {false, true})
                compareText(n.toCommonMark(cmark::CommonMarkOptions{width, soft, smart}),
                            cmark_render_commonmark(c, flag | (smart ? CMARK_OPT_SMART : 0), width), n,
                            cmark::detail::commonMarkCost);
        }
}

// The whole comparison for one input.
void compare(std::string_view s)
{
    for (const bool smart : {false, true}) {
        const int flag = smart ? CMARK_OPT_SMART : 0;
        const auto d = cmark::parse(s, cmark::ParseOptions{smart});
        const CTree c(s, kParse | flag);
        assert(d);
        compareTree(*d, c.root);
        compareRenders(*d, c.root);
        const auto html = cmark::toHtml(s, {}, cmark::ParseOptions{smart});
        assert(html && *html == take(cmark_markdown_to_html(s.data(), s.size(), CMARK_OPT_VALIDATE_UTF8 | flag)));
        ++documents;
    }
}

struct Example {
    std::string markdown, html;
};

// The examples of a file such as spec.txt: 32 backticks and " example", Markdown, ".", HTML, 32 backticks.
std::vector<Example> examples(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::vector<Example> all;
    const std::string fence(32, '`');
    const auto tabs = [](std::string s) {
        for (std::size_t i; (i = s.find("\xE2\x86\x92")) != s.npos;) // the arrow stands for a tab
            s.replace(i, 3, "\t");
        return s;
    };
    int state = 0;
    Example e;
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.compare(0, 40, fence + " example") == 0) {
            state = 1;
            e = {};
        } else if (line == fence) {
            if (state == 2)
                all.push_back({tabs(e.markdown), tabs(e.html)});
            state = 0;
        } else if (state == 1 && line == ".") {
            state = 2;
        } else if (state != 0) {
            (state == 1 ? e.markdown : e.html) += line + '\n';
        }
    }
    return all;
}

void testSpecification(const std::vector<Example>& spec)
{
    cmark::HtmlOptions keep;
    keep.unsafeHtmlAndLinks = true;
    assert(spec.size() == 652); // CommonMark 0.31.2
    for (const Example& e : spec) {
        assert(*cmark::toHtml(e.markdown, keep) == e.html); // what the specification says, not what C does
        compare(e.markdown);
    }
    const auto smart = examples(TESTS "/smart_punct.txt");
    assert(smart.size() > 10);
    for (const Example& e : smart) {
        assert(*cmark::toHtml(e.markdown, keep, cmark::ParseOptions{true}) == e.html);
        compare(e.markdown);
    }
    const auto regression = examples(TESTS "/regression.txt");
    assert(regression.size() > 20);
    for (const Example& e : regression)
        compare(e.markdown);
}

std::string xml(const cmark::Result<cmark::Document>& d)
{
    assert(d);
    return *d->toXml(cmark::XmlOptions{true});
}

void testPieces(const std::vector<Example>& spec)
{
    std::vector<std::string> inputs;
    for (const Example& e : spec)
        inputs.push_back(e.markdown);
    const std::string mark = "\xEF\xBB\xBF";
    for (const std::string& s : {mark + "# a", mark + mark + "# a", mark, mark.substr(0, 1), mark.substr(0, 2),
                                 mark.substr(0, 2) + "# a", mark.substr(0, 1) + mark + "# a", mark + "\r\n# a\r\n\r\nb",
                                 std::string("a\r\n\r\nb\r\rc\n\rd\r"), std::string("a\0b\0\r\n\0", 7),
                                 std::string("\xC4\x84\xE2\x82\xAC\xF0\x9F\x98\x80 \xF0\x9F\x98 \xE2\x82\n\xC4"), std::string()})
        inputs.push_back(s);

    cmark::Parser parser; // one for all
    for (const std::string& s : inputs) {
        const std::string whole = take(cmark_render_xml(CTree(s).root, CMARK_OPT_SOURCEPOS));
        const std::string_view v = s;
        for (std::size_t cut = 0; cut <= s.size(); ++cut) {
            assert(parser.feed(v.substr(0, cut)) && parser.feed("") && parser.feed(v.substr(cut)));
            assert(xml(parser.finish()) == whole);
        }
        for (const char c : s)
            assert(parser.feed(cmark::Input(std::string_view(&c, 1))) && parser.feed(cmark::Input()));
        assert(xml(parser.finish()) == whole);
    }

    // Fix 3: what C does. A mark that starts a later piece of the first line is text, but C drops it.
    const auto inC = [](std::initializer_list<std::string_view> pieces) {
        cmark_parser* p = cmark_parser_new(kParse);
        for (const std::string_view s : pieces)
            cmark_parser_feed(p, s.data(), s.size());
        const CTree tree(cmark_parser_finish(p));
        cmark_parser_free(p);
        return take(cmark_render_xml(tree.root, CMARK_OPT_SOURCEPOS));
    };
    const auto ours = [](std::initializer_list<std::string_view> pieces) {
        cmark::Parser p;
        for (const std::string_view s : pieces)
            assert(p.feed(s));
        return xml(p.finish());
    };
    assert(ours({"a", mark + "b"}) == inC({"a" + mark + "b"}) && inC({"a", mark + "b"}) == inC({"ab"}));
    assert(ours({mark.substr(0, 1), mark.substr(1) + "# a"}) == inC({mark + "# a"}) &&
           inC({mark.substr(0, 1), mark.substr(1) + "# a"}) != inC({mark + "# a"}));
    // CR, nothing, LF: C sees two line ends. (The empty piece points at a real byte, which C reads.)
    assert(ours({"a\r", std::string_view("x", 0), "\nb"}) == inC({"a\r\nb"}) &&
           inC({"a\r", std::string_view("x", 0), "\nb"}) == inC({"a\n\nb"}));
}

void testParser()
{
    cmark::Parser p;
    assert(xml(p.finish()) == take(cmark_render_xml(CTree("").root, CMARK_OPT_SOURCEPOS))); // no pieces: as in C
    assert(p.feed("# one\n[r]: /u\n"));
    cmark::Parser q = std::move(p); // the unfinished document goes with it
    assert(q.feed("\n[r] \"two\""));
    assert(p.feed("three"));        // moved-from: a new one
    assert(*p.finish()->toHtml() == "<p>three</p>\n");
    assert(*q.finish()->toHtml() == "<h1>one</h1>\n<p><a href=\"/u\">r</a> &quot;two&quot;</p>\n");
    assert(q.feed("[r]") && *q.finish()->toHtml() == "<p>[r]</p>\n"); // finish() started a new one, without the links

    cmark::Parser smart(cmark::ParseOptions{true});
    assert(smart.feed("\"a\"") && *smart.finish()->toHtml() == "<p>\xE2\x80\x9C" "a\xE2\x80\x9D</p>\n");
    assert(smart.feed("\"a\"") && *smart.finish()->toHtml() == "<p>\xE2\x80\x9C" "a\xE2\x80\x9D</p>\n"); // still smart
    assert(smart.feed("lost"));
    smart = std::move(q); // frees what it had
    assert(smart.feed("\"a\"") && *smart.finish()->toHtml() == "<p>&quot;a&quot;</p>\n");
    smart = cmark::Parser();
    assert(smart.feed("a\n```\nopen block")); // fix 4: not finished; the leak check at the end sees it

    // Fix 5. The span is a lie, so that the test needs no 256 MiB: a refused piece must not be read.
    const std::uint8_t byte = 'a';
    const cmark::Input huge(&byte, cmark::maxInput + 1), rest(&byte, cmark::maxInput);
    assert(failsWith(cmark::parse(huge), std::errc::value_too_large));
    assert(failsWith(cmark::toHtml(huge), std::errc::value_too_large));
    assert(p.feed("a") && failsWith(p.feed(rest), std::errc::value_too_large)); // the sum counts
    assert(failsWith(p.feed("b"), std::errc::value_too_large));                 // no hole in the middle
    assert(failsWith(p.finish(), std::errc::value_too_large));
    assert(p.feed("c") && *p.finish()->toHtml() == "<p>c</p>\n");
}

void testBadText()
{
    using namespace std::string_view_literals;
    for (const std::string_view s :
         {""sv, "\n"sv, "a"sv, "a\0b"sv, "\0"sv, "\0\n\0"sv, "\xFF\xFE a"sv, "\xC0\x80"sv, "a\xE2\x82"sv, "\xED\xA0\x80"sv,
          "`\xF4\x90\x80\x80`\n\n    \xC4\n\n<b \xFF>"sv, "&#0; &#xD800; &#1114112; &nGt;"sv, "[a](\xC4 \"\xFF\")"sv,
          "\t- a\r\r\n\t\tb\r"sv, "1. a\n1) b\n- c\n\n* d"sv, "0. a\n1. b"sv, "999999999. a\n1. b\n2. c"sv, "a  \nb\\\nc\nd"sv,
          "~~~ x y\n~~~\n```\n`` ```"sv, "<a@b.c> <http://a?b=c&d> [<x>](mailto:x)"sv, "![a *b* `c`\n<i>](u 't')"sv,
          "[a](<x&Tab;y z>)"sv, ".a\n'b\n-c\n+d\n#e\n1.f"sv})
        compare(s);

    // Fix 1. The rest of the text is lost in C.
    const std::string_view bad = "one \xFF two";
    assert(take(cmark_render_commonmark(CTree(bad, 0).root, 0, 0)) == "one \n");
    assert(*cmark::parse(bad)->toCommonMark() == "one \xEF\xBF\xBD two\n");
    // Fix 2. "b" stands in line 2.
    const std::string_view lines = "`a\na` *b*";
    assert(cmark_node_get_start_line(cmark_node_last_child(cmark_node_first_child(CTree(lines, 0).root))) == 1);
    const auto d = cmark::parse(lines);
    const auto p = d->firstChild().lastChild().position();
    assert(p && p->startLine == 2 && p->startColumn == 4 && p->endLine == 2 && p->endColumn == 6);
}

void testSafety()
{
    // What the README says about the default.
    for (const char* url : {"javascript:a", "JavaScript:a", "vbscript:a", "file:///a", "data:text/html,a",
                            "data:image/svg+xml,a", "javascript&colon;a", "&#106;avascript:a"}) {
        const std::string link = "[x](" + std::string(url) + ")", image = "!" + link;
        assert(*cmark::toHtml(link) == "<p><a href=\"\">x</a></p>\n");
        assert(*cmark::toHtml(image) == "<p><img src=\"\" alt=\"x\" /></p>\n");
    }
    // Not at the very start: escaped, so that a browser takes it for a relative address.
    assert(*cmark::toHtml("[x](<&#32;javascript:a>) [x](java&Tab;script:a) [x](&#1;javascript:a)") ==
           "<p><a href=\"%20javascript:a\">x</a> <a href=\"java%09script:a\">x</a> "
           "<a href=\"%01javascript:a\">x</a></p>\n");
    assert(*cmark::toHtml("<script>a</script>\n\nb <i onclick=c>") ==
           "<!-- raw HTML omitted -->\n<p>b <!-- raw HTML omitted --></p>\n");
    assert(*cmark::toHtml("```\"><script>\n<b>\n```\n[\"\\<b>](\"<b> '\"<b>')") ==
           "<pre><code class=\"language-&quot;&gt;&lt;script&gt;\">&lt;b&gt;\n</code></pre>\n"
           "<p><a href=\"%22%3Cb%3E\" title=\"&quot;&lt;b&gt;\">&quot;&lt;b&gt;</a></p>\n");
    // Not dangerous for cmark:
    assert(*cmark::toHtml("![x](http://a/b.png) ![x](data:image/png;base64,a) [x](tel:1)") ==
           "<p><img src=\"http://a/b.png\" alt=\"x\" /> <img src=\"data:image/png;base64,a\" alt=\"x\" /> "
           "<a href=\"tel:1\">x</a></p>\n");
    // The other renderers have no such protection.
    const auto d = cmark::parse("[x](javascript:a) <b>\n\n    \\end{verbatim}\\input{a}\n");
    assert(d->toXml()->find("destination=\"javascript:a\"") != std::string::npos);
    assert(*d->toCommonMark() == "[x](javascript:a) <b>\n\n``` \n\\end{verbatim}\\input{a}\n```\n");
    assert(d->toMan()->find("(javascript:a)") != std::string::npos);
    assert(d->toLatex()->find("\\href{javascript:a}{x}") != std::string::npos);
    assert(d->toLatex()->find("\\begin{verbatim}\n\\end{verbatim}\\input{a}\n") != std::string::npos);
    assert(d->toLatex()->find("<b>") == std::string::npos && d->toMan()->find("<b>") == std::string::npos);
    // A tree changed by the program is filtered in the same way.
    OwnedNode link(NodeType::Link);
    assert(link.setUrl("JAVASCRIPT:a") && *link.toHtml() == "<a href=\"\"></a>");
}

constexpr NodeType kTypes[] = {
    NodeType::Document, NodeType::BlockQuote, NodeType::List,      NodeType::Item,       NodeType::CodeBlock,
    NodeType::HtmlBlock, NodeType::Paragraph, NodeType::Heading,   NodeType::ThematicBreak, NodeType::Text,
    NodeType::SoftBreak, NodeType::LineBreak, NodeType::Code,      NodeType::HtmlInline, NodeType::Emphasis,
    NodeType::Strong,    NodeType::Link,      NodeType::Image};

void testSetters()
{
    using Set = cmark::Result<void> (Node::*)(std::string_view) const;
    using SetC = int (*)(cmark_node*, const char*);
    const std::pair<Set, SetC> texts[] = {{&Node::setLiteral, cmark_node_set_literal},
                                          {&Node::setUrl, cmark_node_set_url},
                                          {&Node::setTitle, cmark_node_set_title},
                                          {&Node::setFenceInfo, cmark_node_set_fence_info}};
    for (const NodeType type : kTypes) {
        const OwnedNode n(type);
        const CTree c(cmark_node_new(static_cast<cmark_node_type>(type)));
        assert(n && n.type() == type && !n.parent() && !n.position());
        compareNode(n, c.root);
        for (const auto& [set, setC] : texts)
            for (const char* s : {"a", "", "\xC4\x85 b\n\"<&", ""}) {
                const auto r = (n.*set)(s);
                assert(r.has_value() == (setC(c.root, s) == 1) && (r || invalid(r)));
                compareNode(n, c.root);
            }
        for (int level = -1; level <= 8; ++level) {
            const auto r = n.setHeadingLevel(level);
            assert(r.has_value() == (cmark_node_set_heading_level(c.root, level) == 1) && (r || invalid(r)));
            compareNode(n, c.root);
        }
        if (type != NodeType::Item)
            compareRenders(n, c.root);
        assert(type == NodeType::List || invalid(n.setList({})));
    }

    const OwnedNode list(NodeType::List);
    const CTree c(cmark_node_new(CMARK_NODE_LIST));
    for (const auto type : {cmark::ListType::Ordered, cmark::ListType::Bullet, cmark::ListType::Ordered})
        for (const auto delimiter : {cmark::Delimiter::Paren, cmark::Delimiter::Period})
            for (const int start : {0, 1, 999999999})
                for (const bool tight : {true, false}) {
                    cmark::List l;
                    l.type = type;
                    l.tight = tight;
                    l.start = start;
                    l.delimiter = delimiter;
                    assert(list.setList(l));
                    assert(cmark_node_set_list_type(c.root, static_cast<cmark_list_type>(type)) &&
                           cmark_node_set_list_delim(c.root, static_cast<cmark_delim_type>(delimiter)) &&
                           cmark_node_set_list_start(c.root, start) && cmark_node_set_list_tight(c.root, tight));
                    compareNode(list, c.root);
                    compareRenders(list, c.root);
                    assert(list.setList(*list.list())); // what is read can be set
                    compareNode(list, c.root);
                }
    for (int bad = 0; bad < 5; ++bad) { // nothing changes when one value is wrong; fix 9: 1000000000
        cmark::List l;
        l.type = bad == 0 ? static_cast<cmark::ListType>(0) : bad == 1 ? static_cast<cmark::ListType>(3) : cmark::ListType::Bullet;
        l.start = bad == 2 ? -1 : bad == 3 ? 1000000000 : 5;
        l.delimiter = bad == 4 ? static_cast<cmark::Delimiter>(0) : cmark::Delimiter::Paren;
        assert(invalid(list.setList(l)));
        compareNode(list, c.root);
    }

    // Fix 6, and the old text stays.
    using namespace std::string_view_literals;
    const OwnedNode text(NodeType::Text);
    assert(text.setLiteral("old"));
    assert(invalid(text.setLiteral("a\0b"sv)) && invalid(text.setLiteral("a\0"sv)));
    for (const auto s : {"\xFF"sv, "a\xC4"sv, "\xC0\x80"sv, "\xE2\x82"sv, "\xED\xA0\x80"sv, "\xF4\x90\x80\x80"sv, "\x80"sv})
        assert(failsWith(text.setLiteral(s), std::errc::illegal_byte_sequence));
    const char one = 'a';
    assert(failsWith(text.setLiteral({&one, cmark::maxInput + 1}), std::errc::value_too_large)); // not read
    assert(text.literal() == "old");
    assert(text.setLiteral(text.literal()->substr(1)) && text.literal() == "ld"); // its own text

    // What counts as UTF-8 is what C can render: every pair of first bytes, with each kind of tail.
    const CTree raw(cmark_node_new(CMARK_NODE_TEXT));
    for (int a = 1; a < 256; ++a)
        for (int b = 1; b < 256; b += a < 0xC0 ? 51 : 1)
            for (const char* tail : {"", "\x80", "\xBF\x80", "z\x80", "\x80z"}) {
                const std::string s = std::string{static_cast<char>(a), static_cast<char>(b)} + tail;
                // C validates its input: a replacement character shows that it did not like it.
                cmark_node_set_literal(raw.root, s.c_str());
                const std::string out = take(cmark_render_latex(raw.root, 0, 0));
                const bool good = cmark::detail::isUtf8(s);
                cmark_node_set_literal(raw.root, (s + "END").c_str());
                assert(good == (take(cmark_render_latex(raw.root, 0, 0)) == out + "END"));
            }
}

// The same call on a wrapped tree and on a C tree. Both must accept or refuse it, and give the same tree.
void testPlacing()
{
    using Put = cmark::Result<Node> (Node::*)(OwnedNode&&) const;
    using PutC = int (*)(cmark_node*, cmark_node*);
    const std::pair<Put, PutC> puts[] = {{&Node::append, cmark_node_append_child},
                                         {&Node::prepend, cmark_node_prepend_child},
                                         {&Node::insertBefore, cmark_node_insert_before},
                                         {&Node::insertAfter, cmark_node_insert_after}};
    int accepted = 0;
    const std::string_view source = "# a *b* [c](d) ![e](f)\n\n> g `h`\n> <i>\n\n1. j\n2. k\n\n***\n    l\n\n<p>";
    for (const NodeType type : kTypes)
        for (std::size_t how = 0; how < 5; ++how)
            for (std::size_t at = 0;; ++at) { // every node of the document
                auto d = cmark::parse(source);
                const CTree c(source);
                const auto all = d->walk();
                const std::vector<Node> nodes(all.begin(), all.end());
                if (at == nodes.size())
                    break;
                const Node node = nodes[at];
                cmark_node* target = nodesOf(c.root)[at];
                compareNode(node, target);

                OwnedNode fresh(type);
                const Node handle = fresh;
                cmark_node* freshC = cmark_node_new(static_cast<cmark_node_type>(type));
                bool ok = false;
                if (how < 4) {
                    const auto r = (node.*puts[how].first)(std::move(fresh));
                    ok = r.has_value();
                    assert(ok ? *r == handle : invalid(r));
                    if (puts[how].second(target, freshC))
                        assert(ok);
                    else
                        cmark_node_free(freshC), assert(!ok);
                } else {
                    auto r = node.replaceWith(std::move(fresh));
                    ok = r.has_value();
                    assert(ok ? *r == node && !node.parent() && !node.next() && !node.previous() : invalid(r));
                    if (cmark_node_replace(target, freshC))
                        assert(ok), cmark_node_free(target);
                    else
                        cmark_node_free(freshC), assert(!ok);
                }
                assert(ok ? !fresh && handle.parent() : fresh && fresh == handle && !handle.parent());
                accepted += ok;
                compareTree(*d, c.root);
                assert(*d->toXml() == take(cmark_render_xml(c.root, 0)));
            }
    assert(accepted > 200);
}

void testOwnership()
{
    auto d = cmark::parse("a *b* c\n\n> d");
    const Node paragraph = d->firstChild(), emphasis = paragraph.firstChild().next();
    OwnedNode out = emphasis.unlink();
    assert(out == emphasis && !emphasis.parent() && *out.toHtml() == "<em>b</em>" && *d->firstChild().toHtml() == "<p>a  c</p>\n");
    assert(!emphasis.unlink() && !d->unlink() && !Node().unlink()); // roots belong to their owners
    assert(out && *d->toHtml() == "<p>a  c</p>\n<blockquote>\n<p>d</p>\n</blockquote>\n");
    assert(orThrow(d->lastChild().firstChild().prepend(std::move(out))) == emphasis && !out);
    assert(invalid(d->append(std::move(out))) && invalid(Node().append(OwnedNode(NodeType::Text)))); // empty ones
    assert(*d->lastChild().toHtml() == "<blockquote>\n<p><em>b</em>d</p>\n</blockquote>\n");
    paragraph.unlink(); // nobody keeps it: freed
    assert(d->firstChild().type() == NodeType::BlockQuote);

    // Into itself: refused, and nothing is lost.
    OwnedNode quote(NodeType::BlockQuote);
    const Node inner = orThrow(quote.append(OwnedNode(NodeType::BlockQuote)));
    const Node text = orThrow(inner.append(OwnedNode(NodeType::Paragraph)));
    assert(invalid(quote.append(std::move(quote))) && invalid(inner.append(std::move(quote))) &&
           invalid(inner.prepend(std::move(quote))) && invalid(text.insertBefore(std::move(quote))) &&
           invalid(text.insertAfter(std::move(quote))) && invalid(inner.replaceWith(std::move(quote))) &&
           invalid(quote.replaceWith(std::move(quote))));
    assert(quote && inner.parent() == quote && text.parent() == inner && !text.next() && !inner.next());

    // A Document is no part of another one.
    cmark::Document whole, other;
    assert(invalid(whole.append(std::move(other))) && other);
    assert(whole.append(std::move(quote)) && !quote && whole.firstChild().firstChild() == inner);

    // Moves. Nodes stay valid.
    cmark::Document moved = std::move(whole);
    assert(!whole && inner.parent().parent() == moved);
    whole = std::move(moved);
    assert(!moved && inner.parent().parent() == whole);
    cmark::Document& self = whole;
    whole = std::move(self);
    assert(whole && inner.parent().parent() == whole);
    const std::string before = *whole.toXml();
    Node& base = whole; // changes which node it speaks of, not what it owns
    base = other;
    assert(whole == other && *other.toHtml() == "");
    base = inner.parent().parent();
    assert(*whole.toXml() == before);

    // An empty Node, also moved-from, has an empty answer to everything.
    for (const Node& n : {Node(), Node(moved), Node(nullptr)}) {
        assert(!n && n.type() == NodeType::Empty && !n.handle() && n == Node() && !n.parent() && !n.next() && !n.previous() &&
               !n.firstChild() && !n.lastChild());
        assert(!n.literal() && !n.url() && !n.title() && !n.fenceInfo() && !n.headingLevel() && !n.list() && !n.position());
        assert(n.children().begin() == n.children().end() && n.walk().begin() == n.walk().end() &&
               n.events().begin() == n.events().end());
        assert(invalid(n.toHtml()) && invalid(n.toXml()) && invalid(n.toMan()) && invalid(n.toLatex()) &&
               invalid(n.toCommonMark()));
        assert(invalid(n.setLiteral("a")) && invalid(n.setHeadingLevel(1)) && invalid(n.setList({})) &&
               invalid(n.insertAfter(OwnedNode(NodeType::Text))) && invalid(n.replaceWith(OwnedNode(NodeType::Text))));
    }
    // No type, or a custom one (fix 10).
    for (const int type : {0, -1, int(CMARK_NODE_CUSTOM_BLOCK), int(CMARK_NODE_CUSTOM_INLINE), 21, 64, 1 << 20})
        assert(!OwnedNode(static_cast<NodeType>(type)));

    static_assert(!std::is_copy_constructible_v<cmark::Document> && !std::is_copy_assignable_v<cmark::Document> &&
                  !std::is_copy_constructible_v<OwnedNode> && !std::is_copy_constructible_v<cmark::Parser>);
    static_assert(std::is_nothrow_move_constructible_v<cmark::Document> && std::is_nothrow_move_assignable_v<cmark::Document> &&
                  std::is_nothrow_move_constructible_v<cmark::Parser> && std::is_nothrow_move_assignable_v<cmark::Parser>);
    static_assert(std::is_constructible_v<Node, cmark::Document&> && !std::is_constructible_v<Node, cmark::Document> &&
                  !std::is_constructible_v<Node, OwnedNode> && std::is_assignable_v<Node&, cmark::Document&> &&
                  !std::is_assignable_v<Node&, OwnedNode>); // a Node of a temporary would dangle
    static_assert(!std::is_constructible_v<OwnedNode, Node> && !std::is_assignable_v<cmark::Document&, Node>);
}

void testLoops()
{
    const auto count = [](const auto& range) { return std::distance(range.begin(), range.end()); };
    // The body takes out the node it stands on, and what is below it.
    auto d = cmark::parse("![a](b) c ![d ![e](f)](g)\n\n![h](i)\n\n- ![j](k)\n- l");
    int images = 0;
    for (Node n : d->walk())
        if (n.type() == NodeType::Image) {
            n.unlink();
            ++images;
        }
    assert(images == 4 && *d->toHtml() == "<p> c </p>\n<p></p>\n<ul>\n<li></li>\n<li>l</li>\n</ul>\n"); // d with e

    // Every node but the root, on the way in and on the way out.
    for (const bool entering : {true, false}) {
        d = cmark::parse("a *b*\n\n> c\n\n- d\n- e\n\n***");
        for (const auto& e : d->events())
            if (e.entering == entering && e.node != *d)
                e.node.unlink();
        assert(entering ? !d->firstChild() : count(d->walk()) == 2); // the way out: a leaf has none
        assert(entering || d->firstChild().type() == NodeType::ThematicBreak);
    }
    d = cmark::parse("a\n\nb\n\nc");
    for (Node n : d->children())
        n.unlink();
    assert(!d->firstChild());

    // Replaced, wrapped, surrounded, and nodes added at the end.
    d = cmark::parse("a *b* c\n\n*d*");
    int seen = 0;
    for (Node n : d->walk()) {
        ++seen;
        if (n.type() == NodeType::Emphasis) {
            const Node strong = orThrow(n.insertBefore(OwnedNode(NodeType::Strong)));
            orThrow(strong.append(n.unlink()));
        } else if (n.type() == NodeType::Text && n.literal() == " c") {
            orThrow(n.insertBefore(OwnedNode(NodeType::SoftBreak)));
            orThrow(n.insertAfter(OwnedNode(NodeType::LineBreak)));
        }
    }
    assert(seen == 1 + 2 + 3 + 1 + 1); // document, paragraphs, "a " <em> " c", LineBreak, <em>
    assert(*d->toHtml() == "<p>a <strong><em>b</em></strong>\n c<br />\n</p>\n<p><strong><em>d</em></strong></p>\n");
    seen = 0;
    for (Node n : d->firstChild().children()) { // surrounded, and still found
        orThrow(n.insertBefore(OwnedNode(NodeType::Code)));
        orThrow(n.insertBefore(OwnedNode(NodeType::Code)));
        if (++seen <= 3)
            orThrow(n.insertAfter(OwnedNode(NodeType::Code)));
    }
    assert(count(d->firstChild().children()) == seen + 2 * seen && seen == 5 + 3);
    for (Node n : d->lastChild().walk())
        if (n.type() == NodeType::Strong)
            orThrow(n.replaceWith(OwnedNode(NodeType::Strong)));
    assert(*d->lastChild().toHtml() == "<p><strong></strong></p>\n");

    // Something added on the way in is found, also when the node goes on the way out.
    d = cmark::parse("-\n\na");
    int items = 0;
    for (const auto& e : d->events())
        if (e.node.type() == NodeType::Item) {
            if (e.entering && ++items == 1)
                orThrow(e.node.insertAfter(OwnedNode(NodeType::Item)));
            if (!e.entering && items == 1)
                e.node.unlink();
        }
    assert(items == 2);

    // A walk stays in its part of the tree, also when that part is taken out.
    d = cmark::parse("> a\n\nb");
    seen = 0;
    for (Node n : d->firstChild().walk()) {
        ++seen;
        if (n.type() == NodeType::BlockQuote)
            n.unlink();
    }
    assert(seen == 1 && count(d->walk()) == 3);
    seen = 0;
    for (Node n : d->firstChild().firstChild().walk())
        seen += n.type() == NodeType::Text;
    assert(seen == 1);
    const auto all = d->walk();
    assert(std::find_if(all.begin(), all.end(), [](Node n) { return n.literal() == "b"; }) != all.end());
}

void testRenderedParts()
{
    // Any node can be rendered, as in C.
    const std::string_view source = "# a *b*\n\n> - c\n>\n>   d\n> - [e](f)\n\n3) g\n   ```h\n   i\n   ```\n4) j";
    const auto d = cmark::parse(source);
    const CTree c(source);
    std::size_t at = 0;
    for (Node n : d->walk())
        compareRenders(n, nodesOf(c.root)[at++], {0, 10});
    assert(invalid(d->toMan(cmark::TextOptions{-1})) && invalid(d->toLatex(cmark::TextOptions{-1})) &&
           invalid(d->toCommonMark(cmark::CommonMarkOptions{-1})));

    // Fix 8. C is not asked: it would crash.
    const OwnedNode item = d->firstChild().next().firstChild().firstChild().unlink();
    assert(item.type() == NodeType::Item && invalid(item.toCommonMark()) && invalid(item.firstChild().toCommonMark()));
    assert(*item.firstChild().firstChild().toCommonMark() == "c" && *item.toHtml() == "<li>\n<p>c</p>\n<p>d</p>\n</li>\n");
    assert(item.toXml() && item.toMan() && item.toLatex());

    // C joins texts in a link while it renders; the output is the same as of one text.
    OwnedNode link(NodeType::Link);
    orThrow(link.setUrl("http://a/b"));
    for (const char* s : {"http:", "//a/b"})
        orThrow(orThrow(link.append(OwnedNode(NodeType::Text))).setLiteral(s));
    assert(*link.toHtml() == "<a href=\"http://a/b\">http://a/b</a>" && link.firstChild().next());
    assert(*link.toCommonMark() == "<http://a/b>" && !link.firstChild().next() && link.firstChild().literal() == "http://a/b");
}

void testLimits()
{
    const auto repeat = [](std::string_view s, int n) {
        std::string r;
        for (int i = 0; i < n; ++i)
            r += s;
        return r;
    };
    // Deep nesting: no recursion in the wrapper, and none in C on these.
    const int deep = 20000;
    for (const std::string& s : {repeat("> ", deep) + "a", repeat("- ", deep) + "a", repeat("*a **a ", deep / 2) + "b" +
                                 repeat(" a** a*", deep / 2), repeat("[", deep) + "a" + repeat("]", deep),
                                 repeat("![", 1000) + "a" + repeat("](b)", 1000), repeat("`a", deep), repeat("<!--", deep)}) {
        const auto d = cmark::parse(s);
        const CTree c(s);
        compareTree(*d, c.root);
        assert(*d->toHtml() == take(cmark_render_html(c.root, 0)) && *d->toXml() == take(cmark_render_xml(c.root, 0)));
    }
    // Where each renderer writes the most for a byte or a node: compareText() checks it against the bound of fix 5.
    for (const char* s : {"\"", "'", "\x1f", "\xE2\x80\x98", "-", ".\n", "***\n", "#\n", "> \n\n", "- \n\n2) \n\n", "~~~ a\n~~~\n",
                          "<p>\n\n", "<b>", "![](') ", "[](\" '\"') ", "a  \n", "` `` ` ", "*a* ", "**a** "})
        compare(repeat(s, 500));
    for (const std::string& s : {repeat(">", 200) + "a\nb", repeat("- ", 100) + "a\n\nb", repeat("1) ", 100) + "a\nb",
                                 repeat("> 1. ", 30) + repeat("a b ", 200), repeat("> - ", 30) + "```\n" + repeat("\n", 200)})
        compare(s);
    // The way out of deep nesting while it is taken apart.
    auto quotes = cmark::parse(repeat(">", deep) + "a");
    int left = 0;
    for (const auto& e : quotes->events())
        if (!e.entering && e.node != *quotes) {
            e.node.unlink();
            ++left;
        }
    assert(left == deep + 1 && !quotes->firstChild());

    // Fix 5: 140 KB of input, and CommonMark that repeats 40 KB of "> " in each of 60000 lines: 2.4 GB. C aborts.
    const auto d = cmark::parse(repeat(">", 20000) + repeat("a\n", 60000));
    assert(failsWith(d->toCommonMark(), std::errc::value_too_large));
    assert(d->toHtml()->size() < 1000000 && d->toLatex() && d->toMan()); // no such prefixes there
    // The bound is not so high that it refuses ordinary texts: 5 MB in a list.
    const auto book = cmark::parse("1. " + repeat("word word\n   ", 400000));
    assert(book->toCommonMark(cmark::CommonMarkOptions{72}) && book->toLatex());
}

void testInput()
{
    using cmark::Input;
    const std::string html = "<p>a</p>\n";
    const std::vector<std::uint8_t> bytes = {'a'};
    const std::string text = "a";
    char buffer[8] = {'a'};
    assert(*cmark::toHtml("a") == html && *cmark::toHtml(text) == html && *cmark::toHtml(std::string_view(text)) == html &&
           *cmark::toHtml(bytes) == html && *cmark::toHtml(std::string_view(buffer, 1)) == html);
    assert(*cmark::toHtml({bytes.data(), bytes.size()}) == html);
    assert(*cmark::toHtml("a\0b") == "<p>a\xEF\xBF\xBD" "b</p>\n"); // not cut
    const struct {
        char text[3], after[2];
    } noNul = {{'a', 'b', 'c'}, {'d', '\0'}};
    assert(Input(noNul.text).size() == 3); // not read past its end
    static_assert(!std::is_constructible_v<Input, const char*> && !std::is_constructible_v<Input, char*> &&
                  !std::is_constructible_v<Input, std::nullptr_t> && !std::is_constructible_v<Input, char (&)[8]> &&
                  !std::is_constructible_v<Input, std::vector<int>> && !std::is_constructible_v<Input, int>);

    try {
        cmark::orThrow(Node().toHtml());
        assert(false);
    } catch (const std::system_error& e) {
        assert(e.code() == std::errc::invalid_argument && std::strstr(e.what(), "an empty Node"));
    }
#if defined(NODE_TEXT) || defined(BULLET_LIST)
#error "the short names of cmark.h got out"
#endif
}

} // namespace

int main()
{
#ifdef _MSC_VER // a failed assert prints and exits instead of opening a dialog
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
#if defined(_MSC_VER) && defined(_DEBUG)
    _CrtMemState before, after, leaked;
    _CrtMemCheckpoint(&before);
#endif
    {
        const auto spec = examples(TESTS "/spec.txt");
        testInput();
        testSpecification(spec);
        testPieces(spec);
        testParser();
        testBadText();
        testSafety();
        testSetters();
        testPlacing();
        testOwnership();
        testLoops();
        testRenderedParts();
        testLimits();
    }
#if defined(_MSC_VER) && defined(_DEBUG) // every block of C and C++ is freed again
    _CrtMemCheckpoint(&after);
    if (_CrtMemDifference(&leaked, &before, &after))
        _CrtMemDumpStatistics(&leaked), assert(!"leak");
#endif
    std::printf("ok: %d documents, %d renders the same as in C, %d refused calls\n", documents, renders, refused);
}
