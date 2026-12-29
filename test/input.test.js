import assert from "node:assert/strict";
import { test } from "node:test";
import { counts, issues, snapshot } from "./support/cst.js";
import { createParser, parse } from "./support/parser.js";

const invalidBytes = Buffer.from([0xff, 0xfe, 0x80]);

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
  const parser = createParser();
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
    const expectedTree = snapshot(parser.parse(source).rootNode);
    for (let bufferSize = 2; bufferSize <= index + 2; bufferSize++) {
      const message = JSON.stringify({ source, bufferSize });
      const root = parser.parse(source, null, { bufferSize }).rootNode;
      assert.deepEqual(snapshot(root), expectedTree, message);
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
  const parser = createParser();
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

test("yaml: damaged plain scalars retain adjacent spaces and following pairs", () => {
  for (const { damage, reason } of [
    { damage: Buffer.from([0]), reason: "invalid_character" },
    { damage: Buffer.from([0xff, 0xfe, 0x80]), reason: "invalid_encoding" },
    { damage: Buffer.from("\ufeff"), reason: "invalid_character" },
  ]) {
    for (const [before, after] of [
      ["one", " two"],
      ["one ", "two"],
      ["one \t", "\t two"],
    ]) {
      for (const { prefix, suffix, field, owner } of [
        {
          prefix: "key: ",
          suffix: "\nnext: value",
          field: "value",
          owner: "block_mapping_pair",
        },
        { prefix: "[", suffix: ", next]", field: null, owner: "flow_sequence" },
        {
          prefix: "? ",
          suffix: "\n: value",
          field: "key",
          owner: "block_mapping_pair",
        },
      ]) {
        const source = Buffer.concat([
          Buffer.from(prefix + before),
          damage,
          Buffer.from(after + suffix),
        ]);
        const at = prefix.length + before.length;
        const nodes = parse(source);
        assert.deepEqual(issues(nodes), [
          ["invalid_syntax", reason, at, at + damage.length],
        ]);
        const scalar = nodes.find(
          ({ kind, start }) =>
            kind === "plain_scalar" && start === prefix.length,
        );
        assert.deepEqual(
          [scalar.field, scalar.end, nodes[scalar.parent].kind],
          [field, source.length - suffix.length, owner],
        );
        assert.deepEqual(
          nodes
            .filter(
              ({ kind, parent }) =>
                kind === "scalar_text" && nodes[parent] === scalar,
            )
            .map(({ start, end }) => source.subarray(start, end).toString()),
          [before, after],
        );
        if (owner === "block_mapping_pair" && field === "value") {
          assert.equal(counts(nodes, ["block_mapping_pair"])[0], 2);
        }
      }
    }
  }
});

test("yaml: damage at a flow line start continues the plain scalar", () => {
  for (const { damage, reason } of [
    { damage: Buffer.from([1]), reason: "invalid_character" },
    { damage: Buffer.from([0xff]), reason: "invalid_encoding" },
    { damage: Buffer.from("\ufeff"), reason: "invalid_character" },
  ]) {
    for (const ending of ["\n", "\r\n", "\r", "\n\n"]) {
      for (const [prefix, suffix] of [
        ["[", "]"],
        ["{k: ", "}"],
        ["{", ": v}"],
        ["[k: ", "]"],
      ]) {
        const before = `one${ending}`;
        const source = Buffer.concat([
          Buffer.from(prefix + before),
          damage,
          Buffer.from(`two${suffix}`),
        ]);
        const at = prefix.length + before.length;
        const nodes = parse(source);
        assert.deepEqual(
          issues(nodes),
          [["invalid_syntax", reason, at, at + damage.length]],
          source.toString(),
        );
        const scalar = nodes.find(
          ({ kind, start }) =>
            kind === "plain_scalar" && start === prefix.length,
        );
        assert.equal(scalar.end, at + damage.length + 3, source.toString());
      }
    }
  }
});

test("yaml: stream character issues do not make following block collections compact", () => {
  for (const { damage, reason } of [
    { damage: Buffer.from([1, 2]), reason: "invalid_character" },
    { damage: Buffer.from([0xff, 0xfe]), reason: "invalid_encoding" },
  ]) {
    for (const prefix of ["", "...\n", "---\na: b\n...\n"]) {
      for (const [content, kind] of [
        ["a: b", "block_mapping"],
        ["- a", "block_sequence"],
      ]) {
        const source = Buffer.concat([
          Buffer.from(prefix),
          damage,
          Buffer.from(content),
        ]);
        const nodes = parse(source);
        assert.deepEqual(issues(nodes), [
          [
            "invalid_syntax",
            reason,
            prefix.length,
            prefix.length + damage.length,
          ],
        ]);
        const issue = nodes.find(({ kind }) => kind === "syntax_issue");
        assert.equal(nodes[issue.parent].kind, "stream");
        const collection = nodes.find(
          (node) =>
            node.kind === kind && node.start === prefix.length + damage.length,
        );
        assert.deepEqual(
          [collection.field, collection.end, nodes[collection.parent].kind],
          ["content", source.length, "document"],
        );
      }
    }
  }
});

test("yaml: tabs before stream character issues follow the next document content", () => {
  for (const { damage, reason } of [
    { damage: Buffer.from([1, 2]), reason: "invalid_character" },
    { damage: Buffer.from([0xff, 0xfe]), reason: "invalid_encoding" },
  ]) {
    for (const prefix of ["", "...\n"]) {
      const tab = prefix.length;
      const end = tab + 1 + damage.length;
      const indentation = [
        "invalid_syntax",
        "tab_in_indentation",
        tab,
        tab + 1,
      ];
      const character = ["invalid_syntax", reason, tab + 1, end];
      for (const { content, expected } of [
        { content: "- a", expected: [indentation, character] },
        { content: " ? a", expected: [indentation, character] },
        { content: "a: b", expected: [indentation, character] },
        { content: '"a: b"', expected: [character] },
        {
          content: "#: c",
          expected: [
            character,
            ["invalid_syntax", "missing_separation", end, end],
          ],
        },
      ]) {
        const source = Buffer.concat([
          Buffer.from(`${prefix}\t`),
          damage,
          Buffer.from(content),
        ]);
        assert.deepEqual(issues(parse(source)), expected, content);
      }
    }
  }
});

test("yaml: stream character issues and tabs do not indent the collections on their line", () => {
  for (const { before, reason } of [
    { before: Buffer.from([1]), reason: "invalid_character" },
    { before: Buffer.from([0xff, 0xfe]), reason: "invalid_encoding" },
    { before: Buffer.from("\t\t"), reason: "tab_in_indentation" },
  ]) {
    for (const { content, collections } of [
      {
        content: "a:\n b: c\nd: e",
        collections: [
          ["block_mapping", 0, 13],
          ["block_mapping", 4, 9],
        ],
      },
      {
        content: "- - a\n  - b\n- c",
        collections: [
          ["block_sequence", 0, 15],
          ["block_sequence", 2, 12],
        ],
      },
    ]) {
      const source = Buffer.concat([before, Buffer.from(content)]);
      const nodes = parse(source);
      assert.deepEqual(
        issues(nodes),
        [["invalid_syntax", reason, 0, before.length]],
        content,
      );
      assert.deepEqual(
        nodes
          .filter(({ kind }) =>
            ["block_mapping", "block_sequence"].includes(kind),
          )
          .map(({ kind, start, end }) => [
            kind,
            start - before.length,
            end - before.length,
          ]),
        collections,
        content,
      );
    }
  }
});
