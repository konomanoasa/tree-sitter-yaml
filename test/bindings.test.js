import assert from "node:assert/strict";
import { test } from "node:test";
import language from "@konomanoasa/tree-sitter-yaml";
import Parser from "tree-sitter";

test("Node.js language parses YAML with the external scanner and exposes node metadata", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  assert.equal(parser.getLanguage(), language);
  const source = "key:\n  - value\n";
  const root = parser.parse(source).rootNode;
  assert.equal(root.type, "stream");
  assert.equal(root.hasError, false);
  assert.equal(root.text, source);
  assert.equal(root.descendantsOfType("block_sequence_entry").length, 1);
  assert.ok(
    language.nodeTypeInfo.some((node) => node.type === "stream" && node.named),
  );
});

test("Node.js packaged highlights capture comment text", () => {
  const parser = new Parser();
  parser.setLanguage(language);
  const root = parser.parse("# hello\n").rootNode;
  const query = new Parser.Query(language, language.HIGHLIGHTS_QUERY);
  assert.deepEqual(
    query.captures(root).map(({ name, node }) => [name, node.text]),
    [
      ["comment", "#"],
      ["comment", " hello"],
    ],
  );
});
