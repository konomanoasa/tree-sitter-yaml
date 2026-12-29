import assert from "node:assert/strict";

export function snapshot(node) {
  return [
    node.type,
    node.isNamed,
    node.isMissing,
    node.startIndex,
    node.endIndex,
    node.startPosition,
    node.endPosition,
    node.children.map((child, index) => [
      node.fieldNameForChild(index),
      snapshot(child),
    ]),
  ];
}

function lineOffsets(bytes) {
  const offsets = [0];
  const newlineByte = 0x0a;
  for (const [index, byte] of bytes.entries()) {
    if (byte === newlineByte) offsets.push(index + 1);
  }
  return offsets;
}

function* cstRows(output) {
  for (const line of output.split("\n")) {
    const match = /^([0-9]+:[0-9]+) +- +([0-9]+:[0-9]+)( +)([^\n]*)$/.exec(
      line,
    );
    if (!match) continue;
    const [, start, end, padding, label] = match;
    const recovery = label.startsWith("•");
    const content = recovery ? label.slice(1) : label;
    if (content.startsWith("`")) continue;
    const width = line.indexOf("-") - 1;
    const depth =
      padding.length - Math.max(0, width - end.length) + Number(recovery);
    yield { start, end, depth, content, line, recovery };
  }
}

export function parseCst(cst, source) {
  const bytes = Buffer.from(source);
  const offsets = lineOffsets(bytes);
  const nodes = [];
  const ancestors = [];
  for (const row of cstRows(cst)) {
    const { start, end, content, depth } = row;
    assert.ok(!row.recovery, cst);
    const label =
      /^(?:([a-z_0-9]+): )?([a-z_0-9]+|ERROR|MISSING|"(?:[^"\\]|\\.)*")/.exec(
        content,
      );
    if (!label) continue;
    const [, field, kind] = label;
    while (ancestors.at(-1)?.depth >= depth) ancestors.pop();
    const parent = ancestors.at(-1)?.index ?? null;
    const [startRow, startColumn] = start.split(":").map(Number);
    const [endRow, endColumn] = end.split(":").map(Number);
    ancestors.push({ depth, index: nodes.length });
    const named = !kind.startsWith('"');
    nodes.push({
      kind: named ? kind : JSON.parse(kind),
      field: field ?? null,
      parent,
      start: offsets[startRow] + startColumn,
      end: offsets[endRow] + endColumn,
    });
  }
  assert.equal(nodes[0]?.kind, "stream", cst);
  assert.equal(nodes[0].end, bytes.length, cst);
  assert.ok(
    !nodes.some(({ kind }) => kind === "ERROR" || kind === "MISSING"),
    cst,
  );
  assertCoverage(nodes, bytes, cst);
  issues(nodes);
  return nodes;
}

const utf8Bom = Buffer.from([0xef, 0xbb, 0xbf]);

function assertCoverage(nodes, bytes, text) {
  const parents = new Set(nodes.map(({ parent }) => parent));
  let covered = bytes.subarray(0, utf8Bom.length).equals(utf8Bom)
    ? utf8Bom.length
    : 0;
  for (const [index, node] of nodes.entries()) {
    if (parents.has(index) || node.start === node.end) continue;
    if (node.start > covered && node.kind === "invalid_encoding") {
      const prefix = bytes.subarray(covered, node.start).toString();
      assert.match(prefix, /^(\\([xuU][0-9A-Fa-f]*)?|%[0-9A-Fa-f]?)$/);
      const issue = nodes[nodes[node.parent].parent];
      const owner = nodes[issue.parent];
      assert.ok(owner.start <= covered && owner.end >= node.end, text);
      covered = node.start;
    }
    assert.equal(node.start, covered, `Unowned or overlapping source: ${text}`);
    covered = node.end;
  }
  assert.equal(covered, bytes.length, `Unowned source suffix: ${text}`);
}

export function issues(nodes) {
  return nodes.flatMap((node, index) => {
    if (node.kind !== "syntax_issue") return [];
    const outcome = nodes[index + 1];
    const reason = nodes[index + 2];
    assert.ok(outcome && reason, "missing issue outcome or reason");
    assert.equal(node.field, "issue");
    assert.ok(["invalid_syntax", "incomplete_syntax"].includes(outcome.kind));
    assert.equal(outcome.parent, index);
    assert.equal(reason.parent, index + 1);
    assert.deepEqual(
      [outcome.start, outcome.end, reason.start, reason.end],
      [node.start, node.end, node.start, node.end],
    );
    return [[outcome.kind, reason.kind, node.start, node.end]];
  });
}

export function counts(nodes, kinds) {
  return kinds.map((kind) => nodes.filter((node) => node.kind === kind).length);
}
