import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import language from "@konomanoasa/tree-sitter-yaml";
import Parser from "tree-sitter";
import { root } from "../scripts/tree-sitter.js";
import nodeTypes from "../src/node-types.json" with { type: "json" };
import { issues, parseCst } from "./support/cst.js";
import { parse } from "./support/parser.js";

function parseCorpus(text) {
  const sections = text.split("==================\n");
  assert.equal(sections.shift(), "", "corpus must begin with a header");
  assert.equal(sections.length % 2, 0, "corpus headers must be paired");
  const cases = [];
  for (let index = 0; index < sections.length; index += 2) {
    const [name, ...attributes] = sections[index].trimEnd().split("\n");
    assert.ok(name, "corpus case must have a name");
    for (const attribute of attributes) {
      assert.equal(
        attribute,
        ":cst",
        `unsupported corpus attribute: ${attribute}`,
      );
    }
    const body = sections[index + 1];
    const end = body.lastIndexOf("\n---\n");
    assert.notEqual(end, -1, `${name}: missing output separator`);
    const input = body.slice(0, end);
    const source = input.endsWith("\r") ? input.slice(0, -1) : input;
    cases.push({ name, source });
  }
  return cases;
}

const corpusDirectory = join(root, "test/corpus");
const corpus = readdirSync(corpusDirectory)
  .sort()
  .flatMap((file) => {
    assert.ok(file.endsWith(".txt"), `unexpected corpus entry: ${file}`);
    const text = readFileSync(join(corpusDirectory, file), "utf8");
    return parseCorpus(text).map((entry) => ({ file, ...entry }));
  });
for (const { file, name, source } of corpus) {
  test(`yaml: corpus source coverage, issue ownership and fresh determinism: ${file}: ${name}`, () => {
    const nodes = parse(source);
    assert.deepEqual(parse(source), nodes);
  });
}

test("yaml: a field lookup in any corpus tree returns the first direct child with that field or nothing", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  const fields = new Set(
    nodeTypes.flatMap(({ fields = {} }) => Object.keys(fields)),
  );
  for (const { file, name, source } of corpus) {
    const nodes = [parser.parse(source).rootNode];
    for (const node of nodes) {
      nodes.push(...node.children);
      const names = node.children.map((_, index) =>
        node.fieldNameForChild(index),
      );
      for (const field of fields)
        assert.equal(
          node.childForFieldName(field)?.id,
          node.children[names.indexOf(field)]?.id,
          `${file}: ${name}: ${node.type}.${field}`,
        );
    }
  }
});

test("corpus inputs retain document markers, BOM, NUL, whitespace and line endings", () => {
  const text = [
    "==================\nEmpty\n==================\n\n---\n(stream)\n\n",
    "==================\nLayout\n:cst\n==================\n",
    "\uFEFF \t\v\f\r\n---\na\n...\n\n\n---\nignored output\n\n",
    "==================\nNUL\n:cst\n==================\n",
    "a\0b\n---\nignored output\n\n",
    "==================\nFinal CR\n:cst\n==================\n",
    "a: b\r\r\n---\nignored output\n",
  ].join("");
  assert.deepEqual(parseCorpus(text), [
    { name: "Empty", source: "" },
    { name: "Layout", source: "\uFEFF \t\v\f\r\n---\na\n...\n\n" },
    { name: "NUL", source: "a\0b" },
    { name: "Final CR", source: "a: b\r" },
  ]);
});

test("corpus input reader rejects unsupported conditions and framing", () => {
  for (const text of [
    "not a corpus file",
    "==================\nUnclosed header\n",
    "==================\n\n==================\na\n---\n",
    "==================\nSkipped\n:skip\n==================\na\n---\n",
    "==================\nNo separator\n==================\na\n",
  ]) {
    assert.throws(() => parseCorpus(text), { code: "ERR_ASSERTION" }, text);
  }
});

const invalidBytes = Buffer.from([0xff, 0xfe, 0x80]);

test("CST decoding preserves fields, parentage, BOM, CRLF, Unicode bytes, and zero-width issues", () => {
  const source = "\ufeff[a,\r\n 名";
  const text = [
    "0:3 - 1:4   stream",
    "0:3 - 1:4     document",
    "0:3 - 1:4       content: flow_sequence",
    "0:3 - 0:4         opening: flow_sequence_open `[`",
    "0:4 - 0:5         plain_scalar",
    "0:4 - 0:5           scalar_text `a`",
    "0:5 - 0:6         flow_separator `,`",
    "0:6 - 1:0         line_break",
    "0:6 - 0:8           `\\r\\n`",
    "1:0 - 1:1         line_prefix",
    "1:0 - 1:1           indentation ` `",
    "1:1 - 1:4         plain_scalar",
    "1:1 - 1:4           scalar_text `名`",
    "1:4 - 1:4         issue: syntax_issue",
    "1:4 - 1:4           incomplete_syntax",
    "1:4 - 1:4             missing_flow_sequence_close",
  ].join("\n");
  const nodes = parseCst(text, source);
  assert.deepEqual(
    nodes.map(({ kind, field, parent, start, end }) => [
      kind,
      field,
      parent,
      start,
      end,
    ]),
    [
      ["stream", null, null, 3, 12],
      ["document", null, 0, 3, 12],
      ["flow_sequence", "content", 1, 3, 12],
      ["flow_sequence_open", "opening", 2, 3, 4],
      ["plain_scalar", null, 2, 4, 5],
      ["scalar_text", null, 4, 4, 5],
      ["flow_separator", null, 2, 5, 6],
      ["line_break", null, 2, 6, 8],
      ["line_prefix", null, 2, 8, 9],
      ["indentation", null, 8, 8, 9],
      ["plain_scalar", null, 2, 9, 12],
      ["scalar_text", null, 10, 9, 12],
      ["syntax_issue", "issue", 2, 12, 12],
      ["incomplete_syntax", null, 12, 12, 12],
      ["missing_flow_sequence_close", null, 13, 12, 12],
    ],
  );
  assert.deepEqual(issues(nodes), [
    ["incomplete_syntax", "missing_flow_sequence_close", 12, 12],
  ]);
});

test("CST coverage allows an escape prefix before a decoding issue only inside its owner", () => {
  const source = Buffer.from([0x22, 0x5c, 0xff, 0x22]);
  const text = [
    "0:0 - 0:4   stream",
    "0:0 - 0:4     document",
    "0:0 - 0:4       content: double_quoted_scalar",
    "0:0 - 0:1         opening: quote_open",
    "0:2 - 0:3         issue: syntax_issue",
    "0:2 - 0:3           invalid_syntax",
    "0:2 - 0:3             invalid_encoding",
    "0:3 - 0:4         closing: quote_close",
  ].join("\n");
  assert.deepEqual(issues(parseCst(text, source)), [
    ["invalid_syntax", "invalid_encoding", 2, 3],
  ]);
  assert.throws(
    () => parseCst(text, Buffer.from([0x22, 0x78, 0xff, 0x22])),
    assert.AssertionError,
  );
  assert.throws(
    () =>
      parseCst(
        text.replace("0:0 - 0:4       content:", "0:2 - 0:4       content:"),
        source,
      ),
    assert.AssertionError,
  );
});

test("CST validation rejects native errors, truncated roots, gaps, and overlapping leaves", () => {
  for (const text of [
    "0:0 - 0:2   •stream",
    "0:0 - 0:2   stream\n0:0 - 0:2     ERROR",
    "0:0 - 0:1   stream",
    "0:0 - 0:2   stream\n0:0 - 0:1     scalar_text",
    "0:0 - 0:2   stream\n0:0 - 0:2     scalar_text\n0:1 - 0:2     scalar_text",
  ]) {
    assert.throws(() => parseCst(text, "ab"), assert.AssertionError, text);
  }
});

test("yaml: stream BOMs separate completed content from explicit documents", () => {
  for (const source of [
    "[]\n\uFEFF---\nx",
    "a: b\n\uFEFF---\nc: d",
    "a\n\uFEFF---\nb",
  ]) {
    const nodes = parse(source);
    assert.deepEqual(issues(nodes), [], source);
    assert.equal(
      nodes.filter(({ kind }) => kind === "document").length,
      2,
      source,
    );
    const bom = nodes.find(({ kind }) => kind === "byte_order_mark");
    assert.equal(bom?.parent, 0, source);
    assert.equal(bom.end - bom.start, 3, source);
  }
});

test("yaml: layout has complete nonoverlapping leaves across physical line endings", () => {
  for (const ending of ["\n", "\r", "\r\n"]) {
    const source = `a : [b, c]${ending}${ending}# end${ending}`;
    const nodes = parse(source);
    assert.deepEqual(issues(nodes), []);
    assert.deepEqual(
      nodes
        .filter(({ kind }) => kind === "line_break")
        .map(({ start, end }) =>
          Buffer.from(source).subarray(start, end).toString(),
        ),
      [ending, ending, ending],
    );
    assert.deepEqual(
      nodes
        .filter(({ kind }) => kind === "separation")
        .map(({ start, end }) => [start, end]),
      [
        [1, 2],
        [3, 4],
        [7, 8],
      ],
    );
  }
});

test("yaml: an escape stops before an independently invalid encoding", () => {
  assert.deepEqual(issues(parse(Buffer.from([34, 92, 255, 34]))), [
    ["invalid_syntax", "invalid_encoding", 2, 3],
  ]);
});

test("yaml: an undecodable byte remains isolated within plain scalar text", () => {
  assert.deepEqual(issues(parse(Buffer.from([97, 255, 98]))), [
    ["invalid_syntax", "invalid_encoding", 1, 2],
  ]);
});
for (const [name, prefix, suffix, owner] of [
  ["comment", "# a", "b\n", "comment"],
  ["block scalar", "|\n  a", "b\n", "block_scalar_line"],
  ["alias name", "*a", "b", "alias"],
  ["anchor name", "&a", "b text", "anchor"],
  ["quoted escape prefix", '"a\\', 'b"', "double_quoted_scalar"],
  ["Unicode escape prefix", '"a\\u12', 'b"', "double_quoted_scalar"],
  ["tag URI escape prefix", "!<tag:%A", "> text", "tag_uri"],
  ["tag suffix escape prefix", "!x%A", " text", "tag_suffix"],
  [
    "directive tag prefix escape",
    "%TAG !x! tag:%A",
    "\n--- text",
    "tag_prefix",
  ],
]) {
  test(`yaml: decoding failure runs in ${name} do not add another violation`, () => {
    const source = Buffer.concat([
      Buffer.from(prefix),
      invalidBytes,
      Buffer.from(suffix),
    ]);
    const nodes = parse(source);
    assert.deepEqual(issues(nodes), [
      [
        "invalid_syntax",
        "invalid_encoding",
        Buffer.byteLength(prefix),
        Buffer.byteLength(prefix) + invalidBytes.length,
      ],
    ]);
    const node = nodes.find(({ kind }) => kind === "syntax_issue");
    assert.equal(nodes[node.parent].kind, owner);
    assert.ok(
      !nodes.some(
        ({ kind }) => kind === "quoted_escape" || kind === "uri_escape",
      ),
    );
  });
}

test("yaml: decoding failures stay isolated across syntax boundaries", () => {
  for (const source of [
    "a: [b, {c: d}]\n",
    "---\na: |2-\n  text\n...\n",
    "&name !tag value\n",
    "!<tag:example%20> x\n",
    "%TAG !x! tag:example/\n--- !x!y\n",
    "%YAML 1.2\n--- x\n",
    String.raw`"a\u1234b"`,
  ]) {
    for (let byte = 0; byte <= source.length; byte++) {
      const input = Buffer.concat([
        Buffer.from(source.slice(0, byte)),
        invalidBytes,
        Buffer.from(source.slice(byte)),
      ]);
      assert.deepEqual(
        issues(parse(input))
          .filter(([, reason]) => reason === "invalid_encoding")
          .map(([, , start, end]) => [start, end]),
        [[byte, byte + invalidBytes.length]],
        JSON.stringify({ source, byte }),
      );
    }
  }
});

test("UTF-16 buffer boundaries inside a surrogate pair keep its leaf and the issues", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  for (const { source, leaf, expected } of [
    {
      source: "#a日本😀éz\n",
      leaf: ["comment_text", "a日本😀éz"],
      expected: [],
    },
    { source: "#😀\n", leaf: ["comment_text", "😀"], expected: [] },
    { source: "|\n 😀\n", leaf: ["scalar_text", "😀"], expected: [] },
    { source: 'key: "a😀b"\n', leaf: ["scalar_text", "a😀b"], expected: [] },
    { source: '"😀"\n', leaf: ["scalar_text", "😀"], expected: [] },
    {
      source: '"\\😀"\n',
      leaf: ["invalid_escape", "\\😀"],
      expected: [["invalid_escape", "\\😀"]],
    },
    {
      source: '"\\x4😀"\n',
      leaf: ["scalar_text", "😀"],
      expected: [["invalid_escape", "\\x4"]],
    },
    { source: "😀: v\n", leaf: ["scalar_text", "😀"], expected: [] },
    { source: "a😀b\n", leaf: ["scalar_text", "a😀b"], expected: [] },
    { source: "a 😀\n", leaf: ["scalar_text", "a 😀"], expected: [] },
    { source: " \t😀- a\n", leaf: ["scalar_text", "😀- a"], expected: [] },
    { source: "&😀 a\n", leaf: ["anchor_name", "😀"], expected: [] },
    { source: "&a😀 a\n", leaf: ["anchor_name", "a😀"], expected: [] },
    {
      source: "!😀!a b\n",
      leaf: ["invalid_tag_handle", "😀"],
      expected: [["invalid_tag_handle", "😀"]],
    },
    {
      source: "!a😀b c\n",
      leaf: ["invalid_tag_character", "😀"],
      expected: [["invalid_tag_character", "😀"]],
    },
    {
      source: "!a%4😀 b\n",
      leaf: ["invalid_tag_character", "😀"],
      expected: [
        ["invalid_uri_escape", "%4"],
        ["invalid_tag_character", "😀"],
      ],
    },
    {
      source: "%Y😀AML\n---\n",
      leaf: ["directive_name", "Y😀AML"],
      expected: [],
    },
    {
      source: "%YAML 1.2😀\n---\n",
      leaf: ["yaml_version_text", "2😀"],
      expected: [["invalid_yaml_version", "1.2😀"]],
    },
    {
      source: "%TAG !😀 a\n---\n",
      leaf: ["invalid_tag_handle", "😀"],
      expected: [
        ["invalid_tag_handle", "😀"],
        ["missing_tag_handle_close", ""],
      ],
    },
    {
      source: "%FOO a😀b\n---\n",
      leaf: ["directive_parameter_text", "a😀b"],
      expected: [],
    },
    {
      source: "|😀\n x\n",
      leaf: ["invalid_header_character", "😀"],
      expected: [["invalid_header_character", "😀"]],
    },
    {
      source: "... 😀\n",
      leaf: ["unexpected_document_end_content", "😀"],
      expected: [["unexpected_document_end_content", "😀"]],
    },
  ]) {
    const index = source.search(/[\ud800-\udbff]/);
    for (let bufferSize = 2; bufferSize <= index + 2; bufferSize++) {
      const message = JSON.stringify({ source, bufferSize });
      const root = parser.parse(source, null, { bufferSize }).rootNode;
      let node = root;
      for (;;) {
        const child = node.children.find(
          ({ startIndex, endIndex }) => startIndex <= index && index < endIndex,
        );
        if (!child) break;
        node = child;
      }
      assert.equal(root.hasError, false, message);
      assert.deepEqual([node.type, node.text], leaf, message);
      assert.deepEqual(
        root
          .descendantsOfType("syntax_issue")
          .map((issue) => [issue.firstChild?.firstChild?.type, issue.text]),
        expected,
        message,
      );
    }
  }
});

test("UTF-16 lone surrogates form one decoding issue up to a surrogate pair", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  for (const { source, expected } of [
    { source: "#\ud800\ud800x\n", expected: [[1, 3]] },
    { source: "#\ud800😀x\n", expected: [[1, 2]] },
    { source: '"a\ud800\ud800b"\n', expected: [[2, 4]] },
    { source: "|\n \ud800\ud800\n", expected: [[3, 5]] },
    { source: "a\udc00😀b\n", expected: [[1, 2]] },
    { source: "\ud800😀: v\n", expected: [[0, 1]] },
  ]) {
    for (let bufferSize = 2; bufferSize <= source.length + 1; bufferSize++) {
      const message = JSON.stringify({ source, bufferSize });
      const root = parser.parse(source, null, { bufferSize }).rootNode;
      assert.equal(root.hasError, false, message);
      assert.deepEqual(
        root
          .descendantsOfType("invalid_encoding")
          .map(({ startIndex, endIndex }) => [startIndex, endIndex]),
        expected,
        message,
      );
    }
  }
});

test("a YAML directive keeps its two digit runs and the separating dot", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  const root = parser.parse("%YAML 1.2\n---\na: b\n").rootNode;
  assert.equal(root.hasError, false);
  assert.deepEqual(
    root.descendantsOfType("yaml_version")[0].children.map((n) => n.text),
    ["1", ".", "2"],
  );
});
