<p align="center">
  <img width="490" src="docs/logo.svg" alt="cmark-cpp: markdown for modern C++">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-17%20%7C%2023-0ea5e9?style=flat-square" alt="C++17 and C++23">
  <img src="https://img.shields.io/badge/cmark-0.31.2-94a3b8?style=flat-square" alt="cmark 0.31.2">
  <img src="https://img.shields.io/badge/wrapper-one%20header-0ea5e9?style=flat-square" alt="the wrapper is one header">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3fb950?style=flat-square" alt="MIT license"></a>
</p>

<p align="center">
  <a href="#-quick-start">Quick start</a> ·
  <a href="#-api">API</a> ·
  <a href="#-errors">Errors</a> ·
  <a href="#-differences-from-the-c-api">Differences from C</a>
</p>

<h1></h1>

<img align="right" width="50%" src="docs/typed.svg" alt="The same job: 17 lines in C, 4 with cmark-cpp">

**The cmark you know, without the pain of C.**

A small C++17/C++23 wrapper for [cmark](https://github.com/commonmark/cmark) 0.31.2, the C library that reads Markdown (CommonMark) and changes it to HTML.

- **Easy:** Markdown to HTML in one call, or a `for` loop over the document.
- **Safe:** the tree frees itself, and every node has exactly one owner.
- **Clear:** errors are values (`std::expected`), or exceptions with `cmark::orThrow`.
- **Small:** one header, C++17 or C++23.
- **Tested:** against the C library and the 652 examples of the CommonMark specification.

<br clear="right">

## 🚀 Quick start

### Step 1. Add it to your project

<details>
<summary><b>As a subfolder</b></summary>
<br>

```cmake
add_subdirectory(cmark-cpp)
target_link_libraries(my_app PRIVATE cmark_cpp::cmark_cpp)
```

</details>

<details>
<summary><b>As an installed package</b></summary>
<br>

First `cmake --install build --prefix <folder>`, then:

```cmake
find_package(cmark_cpp CONFIG REQUIRED) # with -DCMAKE_PREFIX_PATH=<folder>
target_link_libraries(my_app PRIVATE cmark_cpp::cmark_cpp)
```

The install puts `cmark.h`, the library and the two C++17 headers in `cmark_cpp` subfolders, so it does not overwrite the files of a system cmark.

</details>

### Step 2. Use it

```cpp
#include <cmark.hpp>
#include <iostream>

int main()
{
    const auto html = cmark::toHtml("# Hello\n\nThis is **Markdown** and a [link](https://commonmark.org).\n");
    if (!html) {
        std::cerr << html.error().message << '\n';
        return 1;
    }
    std::cout << *html;
}
```

The document tree: a list of headings, removing images and adding a paragraph, here with exceptions (`orThrow` throws `std::system_error`):

```cpp
#include <cmark.hpp>
#include <iostream>

int main()
{
    using cmark::NodeType, cmark::OwnedNode, cmark::orThrow;
    cmark::Document document = orThrow(cmark::parse("# Cat\n\nMy ![cat](cat.png) sleeps.\n\n## Dog\n"));

    for (cmark::Node node : document.walk()) {
        if (node.type() == NodeType::Heading) {
            std::cout << *node.headingLevel() << ": ";
            for (cmark::Node part : node.walk())
                std::cout << part.literal().value_or("");
            std::cout << '\n';
        } else if (node.type() == NodeType::Image) {
            node.unlink(); // nobody takes the removed node: it disappears with everything below it
        }
    }

    OwnedNode paragraph(NodeType::Paragraph), text(NodeType::Text);
    orThrow(text.setLiteral("The end <3"));
    orThrow(paragraph.append(std::move(text)));
    orThrow(document.append(std::move(paragraph)));
    std::cout << orThrow(document.toHtml()) << "---\n" << orThrow(document.toCommonMark());
}
```

A file read in parts:

```cpp
#include <cmark.hpp>
#include <fstream>

cmark::Document readMarkdown(const char* path)
{
    std::ifstream file(path, std::ios::binary);
    cmark::Parser parser;
    char buffer[4096];
    while (file.read(buffer, sizeof buffer), file.gcount() > 0)
        cmark::orThrow(parser.feed(std::string_view(buffer, static_cast<std::size_t>(file.gcount()))));
    return cmark::orThrow(parser.finish());
}
```

## 🔒 Security

By default `toHtml` does two things with the text (checked in the source, `html.c` and `scanners.re`):

- it changes **raw HTML** (blocks and tags in the text) to the comment `<!-- raw HTML omitted -->`;
- it changes **the address of a link or an image** that starts with `javascript:`, `vbscript:`, `file:` or `data:` (in any case) to an empty one. The exception: `data:image/png`, `gif`, `jpeg` and `webp` stay.

Texts, addresses and titles are always written in a way that they cannot close an attribute or a tag.

Only `HtmlOptions::unsafeHtmlAndLinks = true` turns both filters off. Do this only with text from an author that you trust: such HTML can run a script in the browser of the reader.

The default setting does **not** protect from:

- normal addresses: a link to the page of a scammer, an image from a foreign server that sees who reads and when, `tel:`, `mailto:` and any other scheme that is not in the list above;
- addresses in `toXml` and `toCommonMark`, where raw HTML also stays, and in `toLatex` and `toMan`;
- LaTeX commands: a code block with `\end{verbatim}` ends the quote and then works like normal LaTeX. Do not compile the result of `toLatex` from foreign text;
- the size itself: limit the length of the text that you take from strangers (see "Limits").

If you need raw HTML from strangers, pass the result through a separate HTML filter.

## 📖 API

Everything is in the namespace `cmark`. `Result<T>` is `std::expected<T, cmark::Error>`.

| Function | What it does |
|---|---|
| `toHtml(markdown, HtmlOptions = {}, ParseOptions = {})` | Markdown to HTML in one call |
| `parse(markdown, ParseOptions = {})` | a `Document`: the owner of the tree, you can only move it |
| `Parser(ParseOptions = {})`, `feed(part)`, `finish()` | the same from parts, cut anywhere, also in the middle of a character |

Markdown can be any `std::string`, `std::string_view`, string literal, or a `std::vector`, `std::array` or `span` of bytes, without a cast. A plain `char*` pointer does not compile, because it does not say how much data there is: use `std::string_view(p, n)`.

A `Node` is a handle of a node, like an iterator of `std::list`: small, easy to copy, it frees nothing and is valid as long as the node lives. A `Document` is also a node (the root), so everything below works on it too.

| `Node` function | What it does |
|---|---|
| `type()` | `NodeType`, e.g. `Paragraph`, `Heading`, `Text`, `Link` |
| `parent()`, `next()`, `previous()`, `firstChild()`, `lastChild()` | neighbors; an empty `Node` (`if (node)`) when there are none |
| `children()`, `walk()`, `events()` | `for` loops: the children; the whole subtree; the subtree with entering and leaving each node |
| `literal()`, `url()`, `title()`, `fenceInfo()`, `headingLevel()`, `list()` | `std::optional`: `nullopt` when this type of node does not have it |
| `position()` | lines and columns in the source (from 1, columns in bytes) |
| `setLiteral`, `setUrl`, `setTitle`, `setFenceInfo`, `setHeadingLevel`, `setList` | a change of the node |
| `append`, `prepend`, `insertBefore`, `insertAfter` | inserts an `OwnedNode`; after an error the caller still has it |
| `replaceWith(node)`, `unlink()` | takes the node out and gives it as an `OwnedNode`; when nobody takes it, it is freed |
| `toHtml`, `toXml`, `toMan`, `toLatex`, `toCommonMark` | the node and everything below it as text |
| `handle()` | `cmark_node*` for C functions that are not here |

`OwnedNode(NodeType)` is a new node outside the tree. So every node always has one owner: a `Document` or an `OwnedNode`.

In a `for` loop over the tree you can change, remove, replace or move the node at which the loop is, together with everything below it, and add new ones. The others must stay in their place: collect them first and remove them after the loop.

Options are structures with named fields:

| Structure | Fields |
|---|---|
| `ParseOptions` | `smart`: typographic quotes, dashes and ellipses |
| `HtmlOptions` | `unsafeHtmlAndLinks`, `sourcePositions`, `softBreaks` (`Keep`, `Space`, `HardBreak`) |
| `XmlOptions` | `sourcePositions` |
| `TextOptions` (man, LaTeX) | `width`: wrapping of lines (0: none), `softBreaks` |
| `CommonMarkOptions` | `width`, `softBreaks`, `smart`: when the result will be read with `ParseOptions::smart` |

## 🚨 Errors

`Error` has a `code` (`std::error_code`) and a `message`. cmark has no codes of its own, so they are `std::errc`:

| Code | When |
|---|---|
| `value_too_large` | over 256 MiB of Markdown or of text in a node; a result that could be over 1 GiB |
| `invalid_argument` | this type of node does not have it or cannot be there; a wrong value; a NUL character in the text; an empty `Node` |
| `illegal_byte_sequence` | the text for a node is not UTF-8 |

Every text is correct Markdown, so `parse` has no "syntax error".

**No memory:** when there is none in the C code, cmark prints a message to stderr and calls `abort()`. It cannot return such an error, and an exception cannot go through C code. Only copying the result to a `std::string` throws `std::bad_alloc`.

## 🔍 Differences from the C API

These differences from C are there on purpose:

<details>
<summary><b>Show all 9 differences</b></summary>
<br>

1. Bytes that are not UTF-8, and NUL, always become the character U+FFFD. Without a special option C passes bad bytes to HTML, and in man, LaTeX and CommonMark it loses the rest of the text.
2. Positions are always counted correctly. Without the option `SOURCEPOS`, C is wrong after code or a tag with a line end inside.
3. Cutting the text into parts changes nothing. C gets lost on an empty part between CR and LF, and on a BOM mark cut in two.
4. An unfinished `Parser` frees all memory (it ends the parsing). C leaves a leak.
5. A too big input and a too big result are errors. C calls `abort()` when a buffer must grow over 1 GiB.
6. A text with NUL is rejected. C cuts it silently.
7. You cannot insert a node next to itself. In C this makes a loop.
8. `toCommonMark` for a list item taken out of its list is an error. C reads from `NULL`.
9. The number of the first list item is at most 999999999, as in CommonMark. C overflows an `int` when it counts.

</details>

## 🔧 For developers

<details>
<summary><b>Build and test</b></summary>
<br>

You need CMake 3.24 or newer, a C++17 compiler (MSVC 2022, GCC, Clang) and Git. CMake downloads cmark (git, the release tag from the first `GIT_TAG` in `CMakeLists.txt`) and builds only the static library, without the `cmark` program. It also downloads two headers that replace missing types in C++17: [tl::expected](https://github.com/TartanLlama/expected) v1.3.1 and [span-lite](https://github.com/martinmoene/span-lite) v0.11.0. C++23 does not use them.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

```powershell
cmake --build build --config Release
```

```powershell
ctest --test-dir build -C Release --output-on-failure
```

The test compares the tree and the result of each renderer with raw C, and HTML also with the 652 examples of the CommonMark specification.

</details>

<details>
<summary><b>CI</b></summary>
<br>

- **CI** (`.github/workflows/ci.yml`) builds the project and runs the tests on every push to `main` and every PR: GCC and Clang on Ubuntu, MSVC on Windows, in Debug and Release (C++23), GCC in C++17, and GCC with ASan and UBSan (leaks, double free, access outside a buffer, undefined behavior). After the tests it installs the package and builds `test/consumer` with `find_package`, like another project would.
- **Upstream** (`.github/workflows/upstream.yml`) checks every Monday if there is a newer cmark release tag. If yes, it updates the first `GIT_TAG`, builds, runs the tests and opens an issue `Upstream <tag>: tests passed/failed` with the result and a ready change for `CMakeLists.txt` (one issue for each release). You can also start it by hand (Actions → Upstream → Run workflow).

</details>

## 🚧 Limits

- Only CommonMark: tables, strikethrough and task lists from GitHub are in another library (cmark-gfm).
- Not supported: "custom" nodes, user data in nodes and your own allocators. For the first two there is `handle()`.
- `toMan` and `toCommonMark` count the items of a numbered list again at each item: 50 000 items take about half a minute. `toHtml`, `toXml` and `toLatex` do not do this.
- `toCommonMark` refuses documents nested several thousand levels deep, because it estimates the size of the result with a reserve.
- In a build without optimization (Debug), a list nested 30 000 times (60 KB of text) overflows the stack in the C code. 10 000 levels work, and in Release also a million.
- `toLatex` and `toCommonMark` join neighboring `Text` nodes in a link (C does this). The parser does not leave such nodes, but after your own changes the handle of the second one, and a `literal()` read earlier from the first one, are no longer valid.
- A `Node` handle does not check if the node lives, just like an iterator. Keep the `Document` in a variable: the loop `for (Node n : parse(text)->walk())` reads freed memory.
- Do not use one document from two threads at the same time, not even only to render it.

## 📄 License

cmark uses the BSD-2-Clause license, and parts of it MIT (file `COPYING` in the cmark source), and it is linked statically here. The wrapper itself uses the MIT license (file `LICENSE`). The two C++17 headers installed with the package have their own licenses: tl::expected CC0, span-lite Boost Software License 1.0.

---

🤖 AI model used: Claude Opus 5.6 eXtra
