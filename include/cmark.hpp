#pragma once
// C++17/C++23 RAII wrapper for cmark 0.31.2, the CommonMark (Markdown) library: Markdown to HTML in one call, a Parser
// fed in pieces, and a Document whose tree can be read, changed and rendered as HTML, XML, man, LaTeX or CommonMark.
//
// All text is UTF-8. When memory runs out inside cmark, it prints a line on stderr and calls abort(): it cannot report
// the error, and an exception must not pass through its C code.

#ifndef CMARK_NO_SHORT_NAMES
#define CMARK_NO_SHORT_NAMES // no macros such as NODE_TEXT and BULLET_LIST
#endif
#include <cmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace cmark {

// Everything up to maxInput is shared by the C++17 and C++23 variants below.

// The custom nodes of cmark, whose text goes into the output as it is, are left out.
enum class NodeType {
    Empty = CMARK_NODE_NONE, // of an empty Node: there is no node
    // Blocks
    Document = CMARK_NODE_DOCUMENT,
    BlockQuote = CMARK_NODE_BLOCK_QUOTE,
    List = CMARK_NODE_LIST, // holds only Items
    Item = CMARK_NODE_ITEM,
    CodeBlock = CMARK_NODE_CODE_BLOCK,
    HtmlBlock = CMARK_NODE_HTML_BLOCK,
    Paragraph = CMARK_NODE_PARAGRAPH, // holds inlines, as do Heading, Emphasis, Strong, Link and Image
    Heading = CMARK_NODE_HEADING,
    ThematicBreak = CMARK_NODE_THEMATIC_BREAK,
    // Inlines
    Text = CMARK_NODE_TEXT,
    SoftBreak = CMARK_NODE_SOFTBREAK, // a line end in the source
    LineBreak = CMARK_NODE_LINEBREAK, // a hard one, <br />
    Code = CMARK_NODE_CODE,
    HtmlInline = CMARK_NODE_HTML_INLINE,
    Emphasis = CMARK_NODE_EMPH,
    Strong = CMARK_NODE_STRONG,
    Link = CMARK_NODE_LINK,
    Image = CMARK_NODE_IMAGE, // its children are the alternative text
};

enum class ListType { Bullet = CMARK_BULLET_LIST, Ordered = CMARK_ORDERED_LIST };
enum class Delimiter { Period = CMARK_PERIOD_DELIM, Paren = CMARK_PAREN_DELIM }; // "1." or "1)"

struct List {
    ListType type = ListType::Bullet;
    bool tight = false; // no blank lines between the items: HTML has no <p> in them
    // Ordered lists only:
    int start = 1; // 0..999999999, as in CommonMark
    Delimiter delimiter = Delimiter::Period;
};

// Where a node stands in the source. From 1; columns count bytes, and the end belongs to the node.
struct Position {
    int startLine, startColumn, endLine, endColumn;
};

struct ParseOptions {
    bool smart = false; // straight quotes become curly, -- and --- dashes, ... an ellipsis
};

// What a line end inside a paragraph (SoftBreak) becomes.
enum class SoftBreaks {
    Keep,      // a line end
    Space,     // a space
    HardBreak, // a hard line break, <br />
};

struct HtmlOptions {
    // Keeps raw HTML and javascript:, vbscript:, file: and data: addresses. Only for text whose author you trust: it can
    // run scripts in the reader's browser. Without it raw HTML becomes a comment and such an address an empty one.
    bool unsafeHtmlAndLinks = false;
    bool sourcePositions = false; // data-sourcepos="1:1-2:5" on every block
    SoftBreaks softBreaks = SoftBreaks::Keep;
};

struct XmlOptions {
    bool sourcePositions = false; // sourcepos="1:1-2:5"
};

struct TextOptions {
    int width = 0; // wraps lines at this column; 0: no wrapping
    SoftBreaks softBreaks = SoftBreaks::Keep;
};

struct CommonMarkOptions {
    int width = 0; // as in TextOptions; HardBreak turns wrapping off
    SoftBreaks softBreaks = SoftBreaks::Keep;
    bool smart = false; // for a reader with ParseOptions::smart: escapes what it would change
};

struct Error {
    std::error_code code; // compare: e.code == std::errc::invalid_argument
    std::string message;
};

// The most Markdown in one document, and the most text in one node: 256 MiB. cmark counts bytes in an int and calls
// abort() when one of its buffers has to grow over 1 GiB; one byte of input can take three in them.
inline constexpr std::size_t maxInput = std::size_t{1} << 28;

} // namespace cmark

// C++23: std::expected and std::span. Older: the header-only tl::expected and span-lite (which
// itself uses std::span in C++20), fetched by CMake and installed next to this header.
// Each variant opens its own inline namespace, so a program mixing C++17 and C++23 targets gets
// distinct symbols instead of one inline function name with two different return types.
#if __has_include(<version>)
#include <version>
#endif
#if defined(__cpp_lib_expected) && __cpp_lib_expected >= 202202L
#include <expected>
#include <span>
namespace cmark { inline namespace cxx23 {
using std::expected;
using std::span;
using std::unexpected;
#else
#include <nonstd/span.hpp>
#include <tl/expected.hpp>
namespace cmark { inline namespace cxx17 {
using nonstd::span;
using tl::expected;
using tl::unexpected;
#endif

template <class T>
using Result = expected<T, Error>;

// The exception API for every function: throws std::system_error(code, message).
template <class T>
T orThrow(Result<T> r)
{
    if (!r) {
        const Error& e = r.error();
        if (e.message == e.code.message())
            throw std::system_error(e.code); // what() would repeat the same text twice
        throw std::system_error(e.code, e.message);
    }
    if constexpr (!std::is_void_v<T>)
        return std::move(*r);
}

// What every function that reads Markdown takes: a std::string, std::string_view or literal (without the NUL at its
// end), a std::vector, std::array or span of std::uint8_t. Does not own the bytes: like a std::string_view, it is for
// parameters.
class Input : public span<const std::uint8_t> {
    using Span = span<const std::uint8_t>;

public:
    Input() = default;

    template <class T, std::enable_if_t<std::is_convertible_v<const T&, Span>, int> = 0>
    Input(const T& data) : Span(data)
    {
    }

    // Classes only. Not a char*: in f(p, n) the size n would be taken for the next parameter. Say
    // std::string_view(p, n).
    template <class T, std::enable_if_t<std::is_class_v<T> && !std::is_convertible_v<const T&, Span> &&
                                            std::is_convertible_v<const T&, std::string_view>, int> = 0>
    Input(const T& text)
        : Span(reinterpret_cast<const std::uint8_t*>(std::string_view(text).data()), std::string_view(text).size())
    {
    }

    // A literal or a constant array: all of it, but for one NUL at its end. A NUL inside is data.
    template <std::size_t N>
    Input(const char (&text)[N]) : Input(std::string_view(text, text[N - 1] == '\0' ? N - 1 : N))
    {
    }

    // A buffer, not text: say how much of it is data, std::string_view(buf, n).
    template <std::size_t N>
    Input(char (&)[N]) = delete;

    // {pointer, size} and {first, last}, as for a span.
    template <class It, std::enable_if_t<std::is_constructible_v<Span, It, std::size_t>, int> = 0>
    Input(It first, std::size_t size) : Span(first, size)
    {
    }
    template <class It, class End,
              std::enable_if_t<!std::is_integral_v<End> && std::is_constructible_v<Span, It, End>, int> = 0>
    Input(It first, End last) : Span(first, last)
    {
    }
};

namespace detail {

inline unexpected<Error> fail(std::errc e, const char* why)
{
    return unexpected<Error>(Error{std::make_error_code(e), why});
}
inline unexpected<Error> invalid(const char* why) { return fail(std::errc::invalid_argument, why); }

// The same bytes cmark takes as UTF-8. Its man, LaTeX and CommonMark output silently ends a text at the first other one.
inline bool isUtf8(std::string_view s) noexcept
{
    for (std::size_t i = 0; i < s.size();) {
        const auto at = [&](std::size_t k) -> unsigned { return i + k < s.size() ? static_cast<unsigned char>(s[i + k]) : 0; };
        const unsigned c = at(0);
        const std::size_t length = c < 0x80 ? 1 : c < 0xC2 ? 0 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF5 ? 4 : 0;
        for (std::size_t k = 1; k < length; ++k)
            if ((at(k) & 0xC0) != 0x80)
                return false;
        // Not UTF-8 at all; too long a form; half of a surrogate pair; above U+10FFFF
        if (length == 0 || (c == 0xE0 && at(1) < 0xA0) || (c == 0xED && at(1) >= 0xA0) || (c == 0xF0 && at(1) < 0x90) ||
            (c == 0xF4 && at(1) >= 0x90))
            return false;
        i += length;
    }
    return true;
}

inline int flags(SoftBreaks s) noexcept
{
    return s == SoftBreaks::Space ? CMARK_OPT_NOBREAKS : s == SoftBreaks::HardBreak ? CMARK_OPT_HARDBREAKS : 0;
}

// A renderer's text as a std::string. Freed here also when the string gets no memory.
inline std::string take(char* text)
{
    const std::unique_ptr<char, void (*)(void*)> owner(text, cmark_get_default_mem_allocator()->free);
    return owner.get();
}

// Where a loop over a tree stands. It remembers the neighbours of the node, so that it finds the way on when the body of
// the loop takes the node out or frees it.
class Cursor {
public:
    Cursor() = default;
    Cursor(cmark_node* root, cmark_node* first) noexcept : root_(root) { go(first, true); }

    cmark_node* node() const noexcept { return node_; } // NULL: the end
    bool entering() const noexcept { return entering_; }

    // The next event of a cmark_iter: in, down, along, out.
    void step() noexcept
    {
        const bool here = isHere();
        // cmark_node_is_leaf forgets HTML blocks, cmark_iter does not
        if (here && entering_ && !cmark_node_is_leaf(node_) && cmark_node_get_type(node_) != CMARK_NODE_HTML_BLOCK) {
            if (cmark_node* child = cmark_node_first_child(node_))
                go(child, true);
            else
                go(node_, false);
        } else if (node_ == root_) {
            go(nullptr, true); // the same as a new Cursor: the end
        } else if (cmark_node* next = here ? cmark_node_next(node_) : next_) {
            go(next, true);
        } else {
            go(parent_, false);
        }
    }

    void nextSibling() noexcept { go(isHere() ? cmark_node_next(node_) : next_, true); }

private:
    void go(cmark_node* node, bool entering) noexcept
    {
        node_ = node;
        entering_ = entering;
        parent_ = cmark_node_parent(node); // the C functions answer NULL for NULL
        previous_ = cmark_node_previous(node);
        next_ = cmark_node_next(node);
    }

    // Is the node still between its old neighbours? Does not look into it: it may be freed.
    bool isHere() const noexcept
    {
        if (!parent_)
            return true; // nothing takes out the root of a tree
        cmark_node* n = previous_ ? cmark_node_next(previous_) : cmark_node_first_child(parent_);
        while (n && n != node_ && n != next_)
            n = cmark_node_next(n);
        return n == node_;
    }

    cmark_node *root_ = nullptr, *node_ = nullptr, *parent_ = nullptr, *previous_ = nullptr, *next_ = nullptr;
    bool entering_ = true;
};

enum class Order { Children, Walk, Events };
template <Order order>
class Range;

// The most that a renderer writes: so much for a byte of text and for a node. In CommonMark every line also repeats the
// prefixes ("> ", spaces) of all the quotes and lists around it, so that 200 KB of input can give gigabytes.
struct Cost {
    unsigned byte, node;
    bool prefixes;
};
inline constexpr Cost htmlCost{6, 120, false}, xmlCost{6, 300, false}, manCost{3, 100, false}, latexCost{18, 100, false},
    commonMarkCost{7, 100, true};

} // namespace detail

class OwnedNode;

// A node of a Document or OwnedNode. Like an iterator of a std::list: small, to be copied, owns nothing, and valid until
// its node is freed, which happens when its Document or OwnedNode dies and when nobody keeps what unlink() or
// replaceWith() gives back. So hold the Document in a variable: not `for (Node n : parse(text)->walk())`.
//
// An empty Node (`if (node)` is false) says that there is no such node. Every question to it has the empty answer, and
// every change of it is an error. A Node can change its tree, also one taken from a const Document.
class Node {
public:
    Node() = default;
    explicit Node(cmark_node* node) noexcept : node_(node) {}
    Node(const OwnedNode&&) = delete; // the node would be freed at the end of the line
    Node(const Node&) = default;
    Node& operator=(const Node&) = default;
    Node& operator=(const OwnedNode&&) = delete;

    explicit operator bool() const noexcept { return node_ != nullptr; }
    friend bool operator==(const Node& a, const Node& b) noexcept { return a.node_ == b.node_; } // the same node
    friend bool operator!=(const Node& a, const Node& b) noexcept { return a.node_ != b.node_; }

    // For the C functions that are not wrapped.
    cmark_node* handle() const noexcept { return node_; }

    NodeType type() const noexcept { return static_cast<NodeType>(cmark_node_get_type(node_)); }

    Node parent() const noexcept { return Node(cmark_node_parent(node_)); }
    Node next() const noexcept { return Node(cmark_node_next(node_)); }
    Node previous() const noexcept { return Node(cmark_node_previous(node_)); }
    Node firstChild() const noexcept { return Node(cmark_node_first_child(node_)); }
    Node lastChild() const noexcept { return Node(cmark_node_last_child(node_)); }

    // For range-for. children(): one level. walk(): this node and everything below it, parents first. events(): the same
    // with a second Event for the way out of every node that can have children: all you need to write a renderer, without
    // recursion, which deep nesting would turn into a stack overflow.
    // The body of the loop may do anything to the node it stands on and to what is below it, also unlink, replace or move
    // it (then the loop does not go into it), and may add nodes anywhere. All other nodes must stay where they are:
    // collect them first, then unlink them after the loop.
    detail::Range<detail::Order::Children> children() const noexcept;
    detail::Range<detail::Order::Walk> walk() const noexcept;
    detail::Range<detail::Order::Events> events() const noexcept;

    // std::nullopt: this type of node has no such thing. The texts live in the node, until they are set again (but see toLatex()).
    std::optional<std::string_view> literal() const noexcept // Text, Code, CodeBlock, HtmlBlock, HtmlInline
    {
        return text(cmark_node_get_literal(node_));
    }
    std::optional<std::string_view> url() const noexcept { return text(cmark_node_get_url(node_)); }     // Link, Image
    std::optional<std::string_view> title() const noexcept { return text(cmark_node_get_title(node_)); } // Link, Image
    // CodeBlock: what follows the ``` in the source, most often the language
    std::optional<std::string_view> fenceInfo() const noexcept { return text(cmark_node_get_fence_info(node_)); }
    std::optional<int> headingLevel() const noexcept // 1..6
    {
        return type() == NodeType::Heading ? std::optional<int>(cmark_node_get_heading_level(node_)) : std::nullopt;
    }
    std::optional<List> list() const noexcept
    {
        if (type() != NodeType::List)
            return std::nullopt;
        List l;
        l.type = static_cast<ListType>(cmark_node_get_list_type(node_));
        l.tight = cmark_node_get_list_tight(node_) != 0;
        if (l.type == ListType::Ordered) {
            l.start = cmark_node_get_list_start(node_);
            l.delimiter = cmark_node_get_list_delim(node_) == CMARK_PAREN_DELIM ? Delimiter::Paren : Delimiter::Period;
        }
        return l;
    }
    // std::nullopt also for a node that was not parsed, and for SoftBreak and LineBreak, which cmark gives none.
    std::optional<Position> position() const noexcept
    {
        const Position p{cmark_node_get_start_line(node_), cmark_node_get_start_column(node_),
                         cmark_node_get_end_line(node_), cmark_node_get_end_column(node_)};
        return p.startLine == 0 ? std::nullopt : std::optional<Position>(p);
    }

    // Errors of all four: invalid_argument (this type of node has no such text, or a NUL in it, where C would cut it),
    // illegal_byte_sequence (not UTF-8), value_too_large (over maxInput).
    Result<void> setLiteral(std::string_view s) const { return set(cmark_node_set_literal, s); }
    Result<void> setUrl(std::string_view s) const { return set(cmark_node_set_url, s); }
    Result<void> setTitle(std::string_view s) const { return set(cmark_node_set_title, s); }
    Result<void> setFenceInfo(std::string_view s) const { return set(cmark_node_set_fence_info, s); }
    // Errors: invalid_argument (not a heading, or not in 1..6).
    Result<void> setHeadingLevel(int level) const
    {
        if (!cmark_node_set_heading_level(node_, level))
            return detail::invalid(type() == NodeType::Heading ? "the heading level is not in 1..6" : "not a heading");
        return {};
    }
    // Errors: invalid_argument (not a list, or a value that List does not allow); then nothing has changed.
    Result<void> setList(const List& l) const
    {
        if (type() != NodeType::List)
            return detail::invalid("not a list");
        if ((l.type != ListType::Bullet && l.type != ListType::Ordered) ||
            (l.delimiter != Delimiter::Period && l.delimiter != Delimiter::Paren))
            return detail::invalid("no such type of list or delimiter");
        if (l.start < 0 || l.start > 999999999) // above it cmark overflows an int when it numbers the items
            return detail::invalid("the first number of the list is not in 0..999999999");
        cmark_node_set_list_type(node_, static_cast<cmark_list_type>(l.type));
        cmark_node_set_list_tight(node_, l.tight);
        cmark_node_set_list_start(node_, l.start);
        cmark_node_set_list_delim(node_, static_cast<cmark_delim_type>(l.delimiter));
        return {};
    }

    // Put `node`, with everything below it, into this node or next to it, and give a Node for it in its new place.
    // Errors: invalid_argument (a node of this type cannot stand there, such as a Paragraph in a Heading or anything next
    // to the root); then `node` still owns what it did.
    Result<Node> append(OwnedNode&& node) const;
    Result<Node> prepend(OwnedNode&& node) const;
    Result<Node> insertBefore(OwnedNode&& node) const;
    Result<Node> insertAfter(OwnedNode&& node) const;
    // Gives back this node, now out of the tree; it is freed if you do not keep it. Errors: as above.
    Result<OwnedNode> replaceWith(OwnedNode&& node) const;
    // Takes this node, with everything below it, out of the tree. `node.unlink();` alone frees it. Gives an empty one,
    // and changes nothing, for the root of a tree, which its Document or OwnedNode owns.
    OwnedNode unlink() const;

    // This node and everything below it as text: an HTML fragment, a whole XML document (its DTD is CommonMark.dtd), a man
    // page without the header, LaTeX without the preamble, or CommonMark again.
    // Only toHtml() leaves out raw HTML and dangerous links. The other four are not safe for text you do not trust: XML
    // and CommonMark keep both, LaTeX and man keep the links, and a code block can hold LaTeX commands.
    // LaTeX and man have no raw HTML at all: cmark drops it.
    // toMan() and toCommonMark() take time that grows with the square of the length of an ordered list: cmark counts the
    // items anew for each one. 50000 items take half a minute.
    // Errors: value_too_large (the text could be over 1 GiB, where cmark can call abort()), invalid_argument (an empty
    // Node, a negative width).
    Result<std::string> toHtml(const HtmlOptions& o = {}) const
    {
        return render(detail::htmlCost, 0, [&] {
            return cmark_render_html(node_, (o.unsafeHtmlAndLinks ? CMARK_OPT_UNSAFE : 0) |
                                                (o.sourcePositions ? CMARK_OPT_SOURCEPOS : 0) |
                                                detail::flags(o.softBreaks));
        });
    }
    Result<std::string> toXml(const XmlOptions& o = {}) const
    {
        return render(detail::xmlCost, 0,
                      [&] { return cmark_render_xml(node_, o.sourcePositions ? CMARK_OPT_SOURCEPOS : 0); });
    }
    Result<std::string> toMan(const TextOptions& o = {}) const
    {
        return render(detail::manCost, o.width,
                      [&] { return cmark_render_man(node_, detail::flags(o.softBreaks), o.width); });
    }
    // toLatex() and toCommonMark() join Text nodes that stand next to each other in a Link (C does it; the parser never
    // leaves such, only your changes can). After it a Node for the second one is not valid, nor is what literal() gave for
    // the first. Do not call them in a loop that stands inside such a Link.
    Result<std::string> toLatex(const TextOptions& o = {}) const
    {
        return render(detail::latexCost, o.width,
                      [&] { return cmark_render_latex(node_, detail::flags(o.softBreaks), o.width); });
    }
    // Errors: also invalid_argument for an Item that is in no List, and for its children: C crashes on them.
    Result<std::string> toCommonMark(const CommonMarkOptions& o = {}) const
    {
        for (const Node& n : {*this, parent()})
            if (n.type() == NodeType::Item && !n.parent())
                return detail::invalid("a list item without its list has no CommonMark form");
        return render(detail::commonMarkCost, o.width, [&] {
            return cmark_render_commonmark(node_, (o.smart ? CMARK_OPT_SMART : 0) | detail::flags(o.softBreaks), o.width);
        });
    }

private:
    static std::optional<std::string_view> text(const char* s) noexcept
    {
        return s ? std::optional<std::string_view>(s) : std::nullopt;
    }

    Result<void> set(int (*setter)(cmark_node*, const char*), std::string_view s) const
    {
        if (s.size() > maxInput)
            return detail::fail(std::errc::value_too_large, "the text is over 256 MiB");
        if (s.find('\0') != s.npos)
            return detail::invalid("the text has a NUL in it");
        if (!detail::isUtf8(s))
            return detail::fail(std::errc::illegal_byte_sequence, "the text is not UTF-8");
        if (!setter(node_, std::string(s).c_str()))
            return detail::invalid("this type of node has no such text");
        return {};
    }

    Result<Node> put(int (*putter)(cmark_node*, cmark_node*), OwnedNode&& node) const;

    template <class F>
    Result<std::string> render(detail::Cost cost, int width, F call) const;

    cmark_node* node_ = nullptr;
};

struct Event {
    Node node;
    bool entering; // false: on the way out, after its children
};

namespace detail {

template <Order order>
class Range {
public:
    class iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = std::conditional_t<order == Order::Events, Event, Node>;
        using difference_type = std::ptrdiff_t;
        using pointer = const value_type*;
        using reference = value_type;

        iterator() = default;
        explicit iterator(Cursor c) noexcept : cursor_(c) {}

        value_type operator*() const noexcept
        {
            if constexpr (order == Order::Events)
                return {Node(cursor_.node()), cursor_.entering()};
            else
                return Node(cursor_.node());
        }
        iterator& operator++() noexcept
        {
            if constexpr (order == Order::Children) {
                cursor_.nextSibling();
            } else {
                cursor_.step();
                if constexpr (order == Order::Walk)
                    while (cursor_.node() && !cursor_.entering())
                        cursor_.step();
            }
            return *this;
        }
        iterator operator++(int) noexcept
        {
            const iterator old = *this;
            ++*this;
            return old;
        }
        friend bool operator==(const iterator& a, const iterator& b) noexcept
        {
            return a.cursor_.node() == b.cursor_.node() && a.cursor_.entering() == b.cursor_.entering();
        }
        friend bool operator!=(const iterator& a, const iterator& b) noexcept { return !(a == b); }

    private:
        Cursor cursor_;
    };

    explicit Range(cmark_node* node) noexcept
        : begin_(Cursor(node, order == Order::Children ? cmark_node_first_child(node) : node))
    {
    }
    iterator begin() const noexcept { return begin_; }
    iterator end() const noexcept { return {}; }

private:
    iterator begin_;
};

} // namespace detail

inline detail::Range<detail::Order::Children> Node::children() const noexcept
{
    return detail::Range<detail::Order::Children>(node_);
}
inline detail::Range<detail::Order::Walk> Node::walk() const noexcept
{
    return detail::Range<detail::Order::Walk>(node_);
}
inline detail::Range<detail::Order::Events> Node::events() const noexcept
{
    return detail::Range<detail::Order::Events>(node_);
}

// A node, with everything below it, that is in no tree: a new one, or one taken out by unlink(). It is a Node too, and
// frees what it owns. Move-only; empty after a move from it and after append() and the like have put it into a tree.
class OwnedNode : public Node {
public:
    OwnedNode() = default;
    // A Heading has level 1, a List is a bullet list, texts are empty. Empty for NodeType::Empty and for a number that is
    // no NodeType.
    explicit OwnedNode(NodeType type) : OwnedNode(create(type)) {}

    OwnedNode(OwnedNode&& other) noexcept : OwnedNode(other.release()) {}
    OwnedNode& operator=(OwnedNode&& other) noexcept
    {
        own(other.release());
        return *this;
    }

protected:
    explicit OwnedNode(cmark_node* node) noexcept : Node(node), owner_(node) {}

private:
    friend class Node;
    struct Free {
        void operator()(cmark_node* node) const noexcept { cmark_node_free(node); }
    };

    static cmark_node* create(NodeType type)
    {
        const auto t = static_cast<cmark_node_type>(type);
        const bool known = (t >= CMARK_NODE_FIRST_BLOCK && t <= CMARK_NODE_LAST_BLOCK && t != CMARK_NODE_CUSTOM_BLOCK) ||
                           (t >= CMARK_NODE_FIRST_INLINE && t <= CMARK_NODE_LAST_INLINE && t != CMARK_NODE_CUSTOM_INLINE);
        return known ? cmark_node_new(t) : nullptr;
    }
    void own(cmark_node* node) noexcept
    {
        owner_.reset(node);
        static_cast<Node&>(*this) = Node(node);
    }
    cmark_node* release() noexcept
    {
        cmark_node* node = owner_.release();
        own(nullptr);
        return node;
    }

    std::unique_ptr<cmark_node, Free> owner_; // apart from the Node, which `Node& n = document; n = other;` changes
};

inline Result<Node> Node::put(int (*putter)(cmark_node*, cmark_node*), OwnedNode&& node) const
{
    if (!putter(node_, node.owner_.get()))
        return detail::invalid("this type of node cannot stand there");
    return Node(node.release());
}
inline Result<Node> Node::append(OwnedNode&& node) const { return put(cmark_node_append_child, std::move(node)); }
inline Result<Node> Node::prepend(OwnedNode&& node) const { return put(cmark_node_prepend_child, std::move(node)); }
inline Result<Node> Node::insertBefore(OwnedNode&& node) const { return put(cmark_node_insert_before, std::move(node)); }
inline Result<Node> Node::insertAfter(OwnedNode&& node) const { return put(cmark_node_insert_after, std::move(node)); }

inline Result<OwnedNode> Node::replaceWith(OwnedNode&& node) const
{
    if (const auto placed = insertBefore(std::move(node)); !placed)
        return unexpected<Error>(placed.error());
    return unlink();
}

inline OwnedNode Node::unlink() const
{
    if (!parent())
        return {};
    cmark_node_unlink(node_);
    return OwnedNode(node_);
}

namespace detail {

inline constexpr std::uint64_t maxOutput = std::uint64_t{1} << 30; // cmark calls abort() when a buffer has to grow over it

// An upper bound of the size of the output; counts only until it is over maxOutput.
inline std::uint64_t mostOutput(Node root, Cost cost)
{
    std::uint64_t size = 200, prefix = 0;
    for (const Event& e : root.events()) {
        const NodeType t = e.node.type();
        const std::uint64_t own = !cost.prefixes ? 0 : t == NodeType::BlockQuote ? 2 : t == NodeType::Item ? 14 : 0;
        prefix = e.entering ? prefix + own : prefix - own; // "> "; "999999999. " and room for more digits
        if (!e.entering)
            continue;
        size += cost.node + 12 * prefix; // a node starts at most 12 lines
        for (const auto& s : {e.node.literal(), e.node.url(), e.node.title(), e.node.fenceInfo()})
            for (const char c : s.value_or(std::string_view()))
                size += cost.byte + (c == '\n' || c == ' ' ? prefix : 0); // wrapping breaks lines at spaces
        if (size > maxOutput)
            break;
    }
    return size;
}

} // namespace detail

template <class F>
Result<std::string> Node::render(detail::Cost cost, int width, F call) const
{
    if (!node_)
        return detail::invalid("an empty Node");
    if (width < 0)
        return detail::invalid("the width is negative");
    if (detail::mostOutput(*this, cost) > detail::maxOutput)
        return detail::fail(std::errc::value_too_large, "the output could be over 1 GiB");
    return detail::take(call());
}

// Owns the tree of a document; move-only. It is the Node at the root of the tree: document.walk(), document.toHtml().
// Nodes stay valid when it moves; moved-from it is an empty Node. One document must not be used from two threads at the
// same time, not even to render it.
class Document : public OwnedNode {
public:
    Document() : OwnedNode(NodeType::Document) {} // without any text

private:
    friend class Parser;
    explicit Document(cmark_node* root) noexcept : OwnedNode(root) {}
};

// Reads a document in pieces, cut anywhere, also inside a line or a character. Move-only.
// Bytes that are not UTF-8, and NULs, become U+FFFD; a byte order mark at the start is left out.
class Parser {
public:
    explicit Parser(const ParseOptions& options = {}) noexcept : smart_(options.smart) {}
    Parser(Parser&& other) noexcept
        : parser_(std::move(other.parser_)), size_(std::exchange(other.size_, 0)), mark_(std::exchange(other.mark_, 0)),
          smart_(other.smart_)
    {
    }
    Parser& operator=(Parser&& other) noexcept
    {
        parser_ = std::move(other.parser_);
        size_ = std::exchange(other.size_, 0);
        mark_ = std::exchange(other.mark_, 0);
        smart_ = other.smart_;
        return *this;
    }

    // Errors: value_too_large (over maxInput bytes in all). The piece is then left out, and so is every other piece up to
    // finish(), which gives the same error: no document comes out with a part missing.
    Result<void> feed(Input piece)
    {
        if (size_ > maxInput || piece.size() > maxInput - size_) {
            size_ = maxInput + 1;
            return tooLarge();
        }
        size_ += piece.size();
        // C finds the mark only when it is whole in one piece, and then in any piece of the first line.
        while (mark_ < 3 && !piece.empty()) {
            if (piece[0] == byteOrderMark[mark_]) {
                ++mark_;
                piece = Input(piece.subspan(1));
            } else {
                give(byteOrderMark, mark_);
                mark_ = 3;
            }
        }
        if (piece.size() >= 3 && std::equal(byteOrderMark, byteOrderMark + 3, piece.data())) {
            give(piece.data(), 1);
            piece = Input(piece.subspan(1));
        }
        give(piece.data(), piece.size());
        return {};
    }

    // The document made of all the pieces, an empty one if there were none. After it, also after an error, the Parser
    // starts a new one. Errors: as feed().
    Result<Document> finish()
    {
        if (mark_ < 3)
            give(byteOrderMark, mark_);
        mark_ = 0;
        if (std::exchange(size_, 0) > maxInput) {
            parser_.reset();
            return tooLarge();
        }
        open();
        cmark_parser* parser = parser_.release();
        Document document(cmark_parser_finish(parser));
        cmark_parser_free(parser);
        return document;
    }

private:
    struct Free {
        // C frees neither the tree nor the text of the open block together with the parser. Only finishing does.
        void operator()(cmark_parser* p) const noexcept
        {
            cmark_node_free(cmark_parser_finish(p));
            cmark_parser_free(p);
        }
    };

    static unexpected<Error> tooLarge()
    {
        return detail::fail(std::errc::value_too_large, "the Markdown is over 256 MiB");
    }

    cmark_parser* open()
    {
        if (!parser_) // SOURCEPOS: without it C miscounts the positions after a code span of many lines
            parser_.reset(cmark_parser_new(CMARK_OPT_VALIDATE_UTF8 | CMARK_OPT_SOURCEPOS | (smart_ ? CMARK_OPT_SMART : 0)));
        return parser_.get();
    }
    void give(const std::uint8_t* data, std::size_t size)
    {
        if (size != 0) // C looks at the first byte of an empty piece too, and loses count of a CR LF cut in two
            cmark_parser_feed(open(), reinterpret_cast<const char*>(data), size);
    }

    static constexpr std::uint8_t byteOrderMark[3] = {0xEF, 0xBB, 0xBF};

    std::unique_ptr<cmark_parser, Free> parser_; // made by the first piece
    std::size_t size_ = 0;                       // bytes so far; over maxInput after a refused piece
    std::size_t mark_ = 0;                       // how much of the byte order mark was there; 3: past it
    bool smart_;
};

// Errors: value_too_large (over maxInput bytes).
inline Result<Document> parse(Input markdown, const ParseOptions& options = {})
{
    Parser parser(options);
    if (const auto fed = parser.feed(markdown); !fed)
        return unexpected<Error>(fed.error());
    return parser.finish();
}

// Markdown to an HTML fragment. Raw HTML and dangerous links are left out, see HtmlOptions.
// Errors: value_too_large (over maxInput bytes, or the HTML could need over 1 GiB).
inline Result<std::string> toHtml(Input markdown, const HtmlOptions& html = {}, const ParseOptions& options = {})
{
    const auto document = parse(markdown, options);
    if (!document)
        return unexpected<Error>(document.error());
    return document->toHtml(html);
}

}} // namespace cmark::cxx23 or cmark::cxx17
