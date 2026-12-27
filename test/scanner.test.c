#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/tree_sitter/parser.h"

enum { MAXIMUM_OUTDENT_DEPTH = 199 };

#ifdef TREE_SITTER_REUSE_ALLOCATOR
static unsigned live_allocations;
static size_t allocations_before_failure = SIZE_MAX;
static void *reuse_calloc(size_t count, size_t size) {
  if (!allocations_before_failure) return NULL;
  if (allocations_before_failure != SIZE_MAX) allocations_before_failure--;
  void *result = calloc(count, size);
  if (result) live_allocations++;
  return result;
}
static void reuse_free(void *allocation) {
  if (allocation) {
    assert(live_allocations > 0);
    live_allocations--;
  }
  free(allocation);
}
void *(*ts_current_calloc)(size_t, size_t) = reuse_calloc;
void (*ts_current_free)(void *) = reuse_free;
#endif

typedef struct {
  TSLexer lexer;
  const int32_t *input;
  uint32_t length, position, marked;
} Input;

static void mock_advance(TSLexer *lexer, bool skip) {
  (void)skip;
  Input *input = (Input *)lexer;
  if (input->position < input->length) input->position++;
  lexer->lookahead =
    input->position < input->length ? input->input[input->position] : 0;
}
static void mock_mark_end(TSLexer *lexer) {
  ((Input *)lexer)->marked = ((Input *)lexer)->position;
}
static uint32_t mock_get_column(TSLexer *lexer) {
  return ((Input *)lexer)->position;
}
static bool mock_eof(const TSLexer *lexer) {
  return ((const Input *)lexer)->position == ((const Input *)lexer)->length;
}
static Input input(const int32_t *source, uint32_t length) {
  Input result = {0};
  result.input = source;
  result.length = length;
  result.lexer.advance = mock_advance;
  result.lexer.mark_end = mock_mark_end;
  result.lexer.get_column = mock_get_column;
  result.lexer.eof = mock_eof;
  result.lexer.lookahead = length ? source[0] : 0;
  return result;
}

#include "../src/scanner.c"

#define LAYOUT_TOKENS \
  [LINE_BREAK] = true, [COMMENT_START] = true, [SEPARATION] = true, \
  [LINE_PREFIX_START] = true, [LINE_CONTEXT] = true, [BOUNDARY_CHECK] = true

static void test_creation_and_destruction_preserve_allocator_ownership(void) {
  Scanner *scanner = tree_sitter_yaml_external_scanner_create();
  assert(scanner != NULL);
  assert(scanner->indent == -1 && scanner->block_indent == -1);
  assert(scanner->mode == NORMAL && scanner->line && scanner->separated);
#ifdef TREE_SITTER_REUSE_ALLOCATOR
  assert(live_allocations == 1);
#endif
  tree_sitter_yaml_external_scanner_destroy(scanner);
#ifdef TREE_SITTER_REUSE_ALLOCATOR
  assert(live_allocations == 0);
#endif
}
static void test_flow_stack_rejects_capacity_overflow(void) {
  const size_t capacity = SIZE_MAX / 2 + 1;
  FlowStack flows = {.capacity = capacity, .depth = capacity};
  flows.closings = flows.initial;
  assert(!push_flow(&flows, '['));
  assert(flows.closings == flows.initial);
  assert(flows.capacity == capacity && flows.depth == capacity);
}
#ifdef TREE_SITTER_REUSE_ALLOCATOR
static void test_failed_creation_allows_every_scanner_callback(void) {
  allocations_before_failure = 0;
  void *scanner = tree_sitter_yaml_external_scanner_create();
  assert(scanner == NULL);
  char bytes[] = "unchanged";
  assert(tree_sitter_yaml_external_scanner_serialize(scanner, bytes) == 0);
  assert(strcmp(bytes, "unchanged") == 0);
  tree_sitter_yaml_external_scanner_deserialize(scanner, NULL, 0);
  tree_sitter_yaml_external_scanner_deserialize(scanner, bytes, sizeof(bytes));
  Input value = input(NULL, 0);
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  assert(!tree_sitter_yaml_external_scanner_scan(scanner, &value.lexer, valid));
  tree_sitter_yaml_external_scanner_destroy(scanner);
  assert(live_allocations == 0);
  allocations_before_failure = SIZE_MAX;
}
static void test_failed_flow_growth_preserves_existing_storage(void) {
  FlowStack flows = {.capacity = sizeof(flows.initial)};
  flows.closings = flows.initial;
  const size_t grown_capacity = 2 * flows.capacity;
  for (unsigned i = 0; i < grown_capacity; i++) assert(push_flow(&flows, '['));
  assert(live_allocations == 1);
  char *closings = flows.closings;
  allocations_before_failure = 0;
  assert(!push_flow(&flows, '{'));
  assert(flows.closings == closings);
  assert(flows.depth == grown_capacity && flows.capacity == grown_capacity);
  for (unsigned i = 0; i < grown_capacity; i++)
    assert(flows.closings[i] == ']');
  ts_free(flows.closings);
  assert(live_allocations == 0);
  allocations_before_failure = SIZE_MAX;
}
static void
test_failed_key_lookahead_releases_storage_and_preserves_state(void) {
  enum { NESTING_DEPTH = 96 };
  int32_t source[NESTING_DEPTH * 2];
  for (unsigned i = 0; i < NESTING_DEPTH; i++) {
    source[i] = '[';
    source[NESTING_DEPTH + i] = ']';
  }
  Scanner scanner = {.indent = 0, .line = true, .line_context = true};
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[MAPPING_START] = true;
  valid[FLOW_SEQUENCE_START] = true;
  char before[TREE_SITTER_SERIALIZATION_BUFFER_SIZE],
    after[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, before);
  for (size_t allowed = 0; allowed < 2; allowed++) {
    allocations_before_failure = allowed;
    Input value = input(source, NESTING_DEPTH * 2);
    assert(
      !tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
    );
    assert(live_allocations == 0);
    assert(
      size == tree_sitter_yaml_external_scanner_serialize(&scanner, after)
    );
    assert(memcmp(before, after, size) == 0);
  }
  allocations_before_failure = SIZE_MAX;
  Input value = input(source, NESTING_DEPTH * 2);
  assert(tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid));
  assert(value.lexer.result_symbol == FLOW_SEQUENCE_START && value.marked == 0);
  assert(live_allocations == 0);
}
#endif
static void test_restored_dedent_matches_original_at_large_depth(void) {
  enum { INITIAL_INDENT = 100000 };
  Scanner original = {
    .indent = INITIAL_INDENT,
    .mode = NORMAL,
    .line = true,
    .line_context = true
  };
  char bytes[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&original, bytes);
  assert(size <= sizeof(bytes));
  Scanner restored = {0};
  tree_sitter_yaml_external_scanner_deserialize(&restored, bytes, size);
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[DEDENT] = true;
  for (unsigned i = 0; i <= INITIAL_INDENT; i++) {
    Input a = input(NULL, 0), b = input(NULL, 0);
    assert(tree_sitter_yaml_external_scanner_scan(&original, &a.lexer, valid));
    assert(tree_sitter_yaml_external_scanner_scan(&restored, &b.lexer, valid));
    assert(a.lexer.result_symbol == DEDENT && b.lexer.result_symbol == DEDENT);
    assert(original.indent == restored.indent);
  }
  assert(original.indent == -1);
}
static void test_outdent_runs_retain_the_outermost_boundary(void) {
  Scanner scanner = {.indent = 8};
  Input value = input(NULL, 0);
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[OUTDENT] = valid[RESTORE_INDENT] = valid[INDENT] = valid[DEDENT] = true;
  valid[MAPPING_START] = valid[SEQUENCE_START] = true;
  for (unsigned i = 0; i < 4; i++) {
    assert(emit_structure(&scanner, &value.lexer, valid, OUTDENT));
    char saved[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
    unsigned length =
      tree_sitter_yaml_external_scanner_serialize(&scanner, saved);
    tree_sitter_yaml_external_scanner_deserialize(&scanner, saved, length);
    assert(scanner.outdenting && scanner.outdent_count == 1);
  }
  assert(scanner.indent == 4 && scanner.outdent_count == 1);
  assert(emit_structure(&scanner, &value.lexer, valid, MAPPING_START));
  for (unsigned i = 0; i < 2; i++)
    assert(emit_structure(&scanner, &value.lexer, valid, INDENT));
  for (unsigned i = 0; i < 4; i++)
    assert(emit_structure(&scanner, &value.lexer, valid, OUTDENT));
  assert(emit_structure(&scanner, &value.lexer, valid, SEQUENCE_START));
  assert(scanner.indent == 2 && scanner.outdent_count == 2);
  assert(scanner.outdent_origins[0] == 8 && scanner.outdent_origins[1] == 6);
  assert(outdent_boundary(&scanner) == 8);
  char bytes[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, bytes);
  Scanner restored;
  tree_sitter_yaml_external_scanner_deserialize(&restored, bytes, size);
  assert(outdent_boundary(&restored) == 8);
  for (unsigned i = 0; i < 4; i++)
    assert(emit_structure(&restored, &value.lexer, valid, RESTORE_INDENT));
  assert(restored.indent == 6 && restored.outdent_count == 1);
  assert(outdent_boundary(&restored) == 8);
  for (unsigned i = 0; i < 2; i++)
    assert(emit_structure(&restored, &value.lexer, valid, DEDENT));
  for (unsigned i = 0; i < 4; i++)
    assert(emit_structure(&restored, &value.lexer, valid, RESTORE_INDENT));
  assert(restored.indent == 8 && restored.outdent_count == 0);
  assert(outdent_boundary(&restored) == -1);
}
static void test_outdent_capacity_preserves_state_and_fits_serialization(void) {
  enum { MAXIMUM_STATE_BYTES = 1024 };
  Scanner scanner = {.indent = 8};
  scanner.implicit_keys[IMPLICIT_KEY_WORDS - 1] = 1;
  Input value = input(NULL, 0);
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[OUTDENT] = valid[RESTORE_INDENT] = valid[INDENT] = valid[DEDENT] = true;
  valid[MAPPING_START] = true;
  for (unsigned depth = 0; depth < MAXIMUM_OUTDENT_DEPTH; depth++) {
    assert(emit_structure(&scanner, &value.lexer, valid, OUTDENT));
    assert(emit_structure(&scanner, &value.lexer, valid, MAPPING_START));
    assert(scanner.outdent_count == depth + 1);
    assert(scanner.outdent_origins[depth] == 8 + 2 * depth);
    for (unsigned i = 0; i < 3; i++)
      assert(emit_structure(&scanner, &value.lexer, valid, INDENT));
  }
  char before[TREE_SITTER_SERIALIZATION_BUFFER_SIZE],
    after[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, before);
  assert(size <= MAXIMUM_STATE_BYTES && size <= sizeof(before));
  assert(!emit_structure(&scanner, &value.lexer, valid, OUTDENT));
  assert(tree_sitter_yaml_external_scanner_serialize(&scanner, after) == size);
  assert(memcmp(before, after, size) == 0);
  Scanner restored;
  tree_sitter_yaml_external_scanner_deserialize(&restored, before, size);
  assert(restored.outdent_count == MAXIMUM_OUTDENT_DEPTH);
  for (unsigned depth = MAXIMUM_OUTDENT_DEPTH; depth; depth--) {
    for (unsigned i = 0; i < 3; i++)
      assert(emit_structure(&restored, &value.lexer, valid, DEDENT));
    assert(emit_structure(&restored, &value.lexer, valid, RESTORE_INDENT));
    assert(restored.indent == 8 + 2 * (depth - 1));
    assert(restored.outdent_count == depth - 1);
  }
  assert(outdent_boundary(&restored) == -1);
  assert(restored.implicit_keys[IMPLICIT_KEY_WORDS - 1] == 1);
  scanner.implicit_keys[IMPLICIT_KEY_WORDS - 1] = 0;
  size = tree_sitter_yaml_external_scanner_serialize(&scanner, before);
  tree_sitter_yaml_external_scanner_deserialize(&restored, before, size - 1);
  assert(restored.indent == -1 && restored.outdent_count == 0);
}
static void test_failed_scan_preserves_serialized_state(void) {
  Scanner scanner =
    {.indent = 2, .mode = DOUBLE, .flow = 1, .implicit_keys = {5}};
  char before[TREE_SITTER_SERIALIZATION_BUFFER_SIZE],
    after[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, before);
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  const int32_t source[] = {'"'};
  Input value = input(source, COUNT(source));
  assert(
    !tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
  );
  assert(size == tree_sitter_yaml_external_scanner_serialize(&scanner, after));
  assert(memcmp(before, after, size) == 0);
}
static void
test_error_recovery_refuses_all_tokens_without_changing_state(void) {
  Scanner scanner;
  reset_scanner(&scanner);
  char before[TREE_SITTER_SERIALIZATION_BUFFER_SIZE],
    after[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, before);
  bool valid[TOKEN_COUNT];
  for (unsigned i = 0; i < COUNT(valid); i++) valid[i] = true;
  const int32_t source[] = {'[', 'a', ']'};
  Input value = input(source, COUNT(source));
  assert(
    !tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
  );
  assert(value.position == 0 && value.marked == 0);
  assert(size == tree_sitter_yaml_external_scanner_serialize(&scanner, after));
  assert(memcmp(before, after, size) == 0);
}
static void test_lookahead_does_not_extend_missing_issue_range(void) {
  Scanner scanner = {.indent = 0, .mode = PLAIN};
  const int32_t source[] = {' ', ' ', '#', 'x'};
  Input value = input(source, COUNT(source));
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[PLAIN_END] = true;
  assert(tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid));
  assert(value.marked == 0);
  assert(scanner.mode == NORMAL);
}
static void test_flow_entry_start_does_not_scan_collection_body(void) {
  Scanner scanner = {.indent = -1, .flow = 1};
  const int32_t source[] = {'[', '[', 'x', ']', ']', ':', ' ', 'v'};
  Input value = input(source, COUNT(source));
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[IMPLICIT_KEY_START] = true;
  valid[FLOW_SEQ_PAIR_START] = true;
  assert(tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid));
  assert(value.lexer.result_symbol == IMPLICIT_KEY_START);
  assert(value.position == 1 && value.marked == 0);
  value = input(source, COUNT(source));
  memcpy(valid, (bool[TOKEN_COUNT]){LAYOUT_TOKENS}, sizeof(valid));
  valid[FLOW_SEQUENCE_START] = true;
  assert(tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid));
  assert(value.lexer.result_symbol == FLOW_SEQUENCE_START);
  assert(value.position == 1 && value.marked == 0);
}
static void test_flow_layout_lookahead_follows_only_node_ends(void) {
  enum { MAX_SOURCE_CHARACTERS = 8 };
  const struct {
    enum Mode mode;
    const char *source;
    enum Token token;
    unsigned marked, position;
  } cases[] = {
    {NORMAL, "\"#a #b", DOUBLE_OPEN, 1, 2},
    {DOUBLE, "\n\n\nb", SCALAR_LINE_BREAK, 1, 2},
    {COMMENT, "\x16 #c", INVALID_CHARACTER, 1, 2},
    {NORMAL, "!#c\n: v", SHORTHAND_TAG_START, 0, 2},
    {DOUBLE, "\"#c\n: v", QUOTE_CLOSE, 1, 5},
    {PLAIN, "  #c\n: v", PLAIN_END, 0, 6},
  };
  for (unsigned i = 0; i < COUNT(cases); i++) {
    Scanner scanner = {.indent = -1, .flow = 1, .mode = cases[i].mode};
    int32_t source[MAX_SOURCE_CHARACTERS];
    const size_t length = strlen(cases[i].source);
    assert(length <= MAX_SOURCE_CHARACTERS);
    for (size_t j = 0; j < length; j++) source[j] = cases[i].source[j];
    Input value = input(source, (uint32_t)length);
    bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
    valid[cases[i].token] = true;
    assert(
      tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
    );
    assert(value.lexer.result_symbol == cases[i].token);
    assert(value.marked == cases[i].marked);
    assert(value.position == cases[i].position);
  }
}
static void
test_block_key_lookahead_survives_indentation_and_restoration(void) {
  Scanner scanner = {
    .indent = -1,
    .column = 3,
    .line = true,
    .line_context = true,
    .line_indent = 3
  };
  const int32_t source[] = {'[', 'a', '"', 'b', ']', ':', ' ', 'v'};
  Input value = input(source, COUNT(source));
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[INDENT] = true;
  valid[MAPPING_START] = true;
  valid[FLOW_SEQUENCE_START] = true;
  assert(tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid));
  assert(value.lexer.result_symbol == INDENT && value.marked == 0);
  assert(value.position == 7 && scanner.block_kind == MAPPING_START + 1);

  char bytes[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size = tree_sitter_yaml_external_scanner_serialize(&scanner, bytes);
  Scanner restored = {0};
  tree_sitter_yaml_external_scanner_deserialize(&restored, bytes, size);
  value = input(source, COUNT(source));
  assert(
    tree_sitter_yaml_external_scanner_scan(&restored, &value.lexer, valid)
  );
  assert(value.lexer.result_symbol == INDENT && value.marked == 0);
  assert(value.position == 1 && restored.block_kind == MAPPING_START + 1);

  const int32_t colon[] = {':', ' ', 'v'};
  value = input(colon, sizeof(colon) / sizeof(colon[0]));
  memcpy(valid, (bool[TOKEN_COUNT]){LAYOUT_TOKENS}, sizeof(valid));
  valid[VALUE_INDICATOR] = true;
  assert(
    tree_sitter_yaml_external_scanner_scan(&restored, &value.lexer, valid)
  );
  assert(value.lexer.result_symbol == VALUE_INDICATOR && value.marked == 1);
  assert(restored.block_kind == 0);
}
static void test_deep_mismatched_key_lookahead_releases_its_storage(void) {
  enum { NESTING_DEPTH = 96 };
  const struct {
    int32_t inner[2];
    bool has_value;
    enum Token expected;
  } cases[] = {
    {{'{', 'a'}, true, MAPPING_START},
    {{'{', 'a'}, false, FLOW_SEQUENCE_START},
    {{'a', '}'}, true, FLOW_SEQUENCE_START},
  };
  const int32_t suffix[] = {':', ' ', 'v'};
  enum {
    INNER_LENGTH = sizeof(cases[0].inner) / sizeof(cases[0].inner[0]),
    SUFFIX_LENGTH = sizeof(suffix) / sizeof(suffix[0]),
    KEY_LENGTH = NESTING_DEPTH * 2 + INNER_LENGTH,
  };
  int32_t source[KEY_LENGTH + SUFFIX_LENGTH];
  for (unsigned i = 0; i < NESTING_DEPTH; i++) {
    source[i] = '[';
    source[NESTING_DEPTH + INNER_LENGTH + i] = ']';
  }
  memcpy(source + KEY_LENGTH, suffix, sizeof(suffix));
  for (unsigned i = 0; i < COUNT(cases); i++) {
    Scanner scanner = {.indent = 0, .line = true, .line_context = true};
    memcpy(source + NESTING_DEPTH, cases[i].inner, sizeof(cases[i].inner));
    Input value =
      input(source, KEY_LENGTH + (cases[i].has_value ? SUFFIX_LENGTH : 0));
    bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
    valid[MAPPING_START] = true;
    valid[FLOW_SEQUENCE_START] = true;
    assert(
      tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
    );
    assert(value.lexer.result_symbol == cases[i].expected);
    assert(value.marked == 0);
#ifdef TREE_SITTER_REUSE_ALLOCATOR
    assert(live_allocations == 0);
#endif
  }
}

static void test_all_state_fields_survive_restoration(void) {
  enum { MAXIMUM_EMPTY_STATE_BYTES = 32 };
  Scanner original = {
    .indent = INT64_MAX,
    .outdent_count = MAXIMUM_OUTDENT_DEPTH,
    .outdenting = true,
    .flow = UINT32_MAX,
    .column = UINT32_MAX,
    .unindented = UINT32_MAX,
    .mode = DIRECTIVE_PREFIX,
    .line = true,
    .prefix = true,
    .first = true,
    .json = true,
    .continuation = true,
    .quote_line_empty = true,
    .line_indent = UINT32_MAX,
    .tab_invalid = true,
    .prefix_tab = true,
    .indent_checked = true,
    .line_prefixed = true,
    .scalar_indent = true,
    .line_head = -1,
    .line_context = true,
    .layout_only = true,
    .line_mapping_key = true,
    .prefix_invalid = true,
    .separated = true,
    .key_state = BLOCK_KEY_ENDED,
    .colon_line_only = true,
    .first_pair = true,
    .block_indent = INT64_MAX,
    .block_explicit_indent = true,
    .header_separated = true,
    .return_mode = BLOCK_HEADER,
    .block_leading = true,
    .block_empty = true,
    .block_prefix = true,
    .block_layout_lines = UINT32_MAX,
    .marker_eof = true,
    .boundary = DOCUMENT_END_LINE,
    .boundary_checked = true,
    .document_started = true,
    .document_start_line = true,
    .document_content = true,
    .after_document_end = true,
    .block_out = true,
    .handle_form = NAMED_HANDLE,
    .properties_ready = true,
    .property_separation_notified = true,
    .property_keys = ANCHOR_KEY | TAG_KEY,
    .boundary_pending = DOCUMENT_START_LINE,
    .prefix_eof = PREFIX_INDENTATION | PREFIX_TAB,
    .provisional_indent = INT64_MAX,
    .directive_kind = TAG_DIRECTIVE,
    .directive_handle = true,
    .value_separation = true,
    .scalar_spaces = UINT32_MAX,
    .scalar_tab = true,
    .explicit_document_required = true,
    .eof_continuation = true,
    .block_eof = true,
    .block_kind = MAPPING_START + 1,
  };
  for (unsigned i = 0; i < original.outdent_count; i++)
    original.outdent_origins[i] = UINT32_MAX - i;
  const unsigned key_words =
    sizeof(original.implicit_keys) / sizeof(original.implicit_keys[0]);
  for (unsigned i = 0; i < key_words - 1; i++)
    original.implicit_keys[i] = UINT64_C(0x1020304050607080) + i;
  original.implicit_keys[key_words - 1] = 1;
  char before[TREE_SITTER_SERIALIZATION_BUFFER_SIZE],
    after[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned size =
    tree_sitter_yaml_external_scanner_serialize(&original, before);
  assert(size <= sizeof(before));
  Scanner restored = {0};
  tree_sitter_yaml_external_scanner_deserialize(&restored, before, size);
  assert(size == tree_sitter_yaml_external_scanner_serialize(&restored, after));
  assert(memcmp(before, after, size) == 0);
  assert(restored.outdent_count == MAXIMUM_OUTDENT_DEPTH);
  for (unsigned i = 0; i < restored.outdent_count; i++)
    assert(restored.outdent_origins[i] == UINT32_MAX - i);
  assert(
    restored.indent == original.indent &&
    restored.block_indent == original.block_indent
  );
  assert(restored.flow == original.flow && restored.column == original.column);
  assert(restored.unindented == original.unindented);
  assert(
    restored.line_indent == original.line_indent &&
    restored.line_head == original.line_head
  );
  assert(
    restored.directive_kind == original.directive_kind &&
    restored.directive_handle
  );
  assert(
    restored.value_separation &&
    restored.scalar_spaces == original.scalar_spaces
  );
  assert(restored.scalar_tab && restored.explicit_document_required);
  assert(restored.quote_line_empty);
  assert(restored.block_kind == MAPPING_START + 1);
  assert(restored.eof_continuation && restored.block_eof);
  assert(restored.property_keys == (ANCHOR_KEY | TAG_KEY));
  assert(restored.boundary_pending == DOCUMENT_START_LINE);
  assert(restored.prefix_eof == (PREFIX_INDENTATION | PREFIX_TAB));
  assert(restored.provisional_indent == original.provisional_indent);
  assert(restored.block_layout_lines == original.block_layout_lines);
  assert(restored.marker_eof && restored.first_pair);
  assert(restored.document_start_line);
  assert(restored.key_state == BLOCK_KEY_ENDED && restored.colon_line_only);
  assert(
    restored.outdenting &&
    restored.line &&
    restored.prefix &&
    restored.first &&
    restored.json &&
    restored.continuation &&
    restored.tab_invalid &&
    restored.prefix_tab &&
    restored.indent_checked &&
    restored.line_prefixed &&
    restored.scalar_indent &&
    restored.line_context &&
    restored.layout_only &&
    restored.line_mapping_key &&
    restored.prefix_invalid &&
    restored.separated &&
    restored.block_explicit_indent &&
    restored.header_separated &&
    restored.block_leading &&
    restored.block_empty &&
    restored.block_prefix &&
    restored.boundary_checked &&
    restored.document_started &&
    restored.document_content &&
    restored.after_document_end &&
    restored.block_out &&
    restored.properties_ready &&
    restored.property_separation_notified
  );
  assert(
    restored.mode == DIRECTIVE_PREFIX && restored.return_mode == BLOCK_HEADER
  );
  assert(
    restored.boundary == DOCUMENT_END_LINE &&
    restored.handle_form == NAMED_HANDLE
  );
  assert(
    memcmp(
      original.implicit_keys,
      restored.implicit_keys,
      sizeof(original.implicit_keys)
    ) == 0
  );
  tree_sitter_yaml_external_scanner_deserialize(&restored, NULL, 0);
  assert(restored.indent == -1 && restored.block_indent == -1);
  assert(restored.mode == NORMAL && restored.line && restored.separated);
  assert(!restored.properties_ready && !restored.directive_handle);
  assert(!restored.quote_line_empty);
  assert(restored.block_layout_lines == 0 && !restored.marker_eof);
  assert(!restored.eof_continuation && !restored.block_eof);
  assert(!restored.property_keys);
  assert(!restored.boundary_pending && !restored.prefix_eof);
  assert(restored.provisional_indent == -2);
  assert(!restored.first_pair);
  assert(!restored.document_start_line);
  assert(restored.key_state == KEY_NONE && !restored.colon_line_only);
  assert(
    tree_sitter_yaml_external_scanner_serialize(&restored, after) <=
    MAXIMUM_EMPTY_STATE_BYTES
  );
}

static void
test_integer_boundaries_survive_restoration_and_reject_truncation(void) {
  const struct {
    int64_t indent;
    uint32_t column;
    int32_t head;
    uint8_t mode;
  } cases[] = {
    {-1, 0, 0, NORMAL},
    {254, 255, 255, UINT8_MAX},
    {255, 256, 256, UINT8_MAX},
    {65534, 65535, 65535, UINT8_MAX},
    {65535, 65536, 65536, UINT8_MAX},
    {UINT32_MAX, UINT32_MAX, INT32_MAX, UINT8_MAX},
    {INT64_MAX, UINT32_MAX, INT32_MIN, UINT8_MAX},
  };
  char buffer[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  for (unsigned i = 0; i < COUNT(cases); i++) {
    Scanner original;
    reset_scanner(&original);
    original.indent = original.block_indent = cases[i].indent;
    original.provisional_indent = cases[i].indent;
    original.column = cases[i].column;
    original.line_head = cases[i].head;
    original.mode = cases[i].mode;
    unsigned size =
      tree_sitter_yaml_external_scanner_serialize(&original, buffer);
    Scanner restored;
    tree_sitter_yaml_external_scanner_deserialize(&restored, buffer, size);
    assert(restored.indent == cases[i].indent);
    assert(restored.block_indent == cases[i].indent);
    assert(restored.provisional_indent == cases[i].indent);
    assert(restored.column == cases[i].column);
    assert(restored.line_head == cases[i].head);
    assert(restored.mode == cases[i].mode);
    for (unsigned length = 0; length < size; length++) {
      tree_sitter_yaml_external_scanner_deserialize(&restored, buffer, length);
      assert(restored.indent == -1 && restored.block_indent == -1);
      assert(restored.provisional_indent == -2 && restored.column == 0);
      assert(restored.mode == NORMAL && restored.line && restored.separated);
    }
  }
  memset(buffer, 0xff, sizeof(buffer));
  Scanner restored;
  tree_sitter_yaml_external_scanner_deserialize(
    &restored,
    buffer,
    sizeof(buffer)
  );
  assert(restored.indent == -1 && restored.outdent_count == 0);
  assert(
    restored.provisional_indent == -2 && restored.line && restored.separated
  );
}

static void
test_mapping_context_does_not_depend_on_whether_a_pair_may_start(void) {
  enum { MAX_SOURCE_CHARACTERS = 3 };
  const struct {
    const char *source;
    enum Token token;
    bool prefix_invalid;
  } cases[] = {
    {"- a", UNEXPECTED_COLLECTION_CONTENT_START, false},
    {"  a", LINE_PREFIX_START, true},
  };
  for (unsigned i = 0; i < COUNT(cases); i++) {
    int32_t source[MAX_SOURCE_CHARACTERS];
    const size_t length = strlen(cases[i].source);
    assert(length <= MAX_SOURCE_CHARACTERS);
    for (size_t j = 0; j < length; j++) source[j] = cases[i].source[j];
    for (unsigned pair_start = 0; pair_start < 2; pair_start++) {
      Scanner scanner = {.indent = 0, .line = true, .boundary_checked = true};
      bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
      valid[MAPPING_END] = true;
      valid[UNEXPECTED_COLLECTION_CONTENT_START] = true;
      valid[PAIR_START] = pair_start != 0;
      const enum Token tokens[] = {LINE_CONTEXT, cases[i].token};
      for (unsigned j = 0; j < COUNT(tokens); j++) {
        Input value = input(source, (uint32_t)length);
        assert(
          tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
        );
        assert(value.lexer.result_symbol == tokens[j] && value.marked == 0);
      }
      assert(scanner.prefix_invalid == cases[i].prefix_invalid);
    }
  }
}

static void test_text_after_a_node_does_not_change_the_state_inside_it(void) {
  const int32_t source[] = {'[', 'a', ']', '\n'};
  char states[2][TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned sizes[2];
  for (unsigned breaks = 0; breaks < 2; breaks++) {
    Scanner scanner = {.boundary_checked = true, .provisional_indent = -2};
    const enum Token tokens[] = {FLOW_SEQUENCE_START, FLOW_SEQUENCE_OPEN};
    for (unsigned i = 0; i < COUNT(tokens); i++) {
      bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
      valid[tokens[i]] = true;
      Input value = input(source, 3 + breaks);
      assert(
        tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
      );
      assert(value.lexer.result_symbol == tokens[i] && value.marked == i);
    }
    sizes[breaks] =
      tree_sitter_yaml_external_scanner_serialize(&scanner, states[breaks]);
  }
  assert(sizes[0] == sizes[1] && !memcmp(states[0], states[1], sizes[0]));
}

static void test_unicode_escape_boundaries_preserve_tokens_and_ranges(void) {
  enum { MAX_ESCAPE_CHARACTERS = 10 };
  const struct {
    const char *source;
    enum Token token;
    unsigned end;
  } cases[] = {
    {"\\U", INCOMPLETE_ESCAPE, 2},
    {"\\n", SIMPLE_ESCAPE, 2},
    {"\\x410", BYTE_ESCAPE, 2},
    {"\\u0041", SHORT_ESCAPE, 2},
    {"\\U00000000", LONG_ESCAPE, 2},
    {"\\U0010FFFF", LONG_ESCAPE, 2},
    {"\\UFFFFFFFF", INVALID_ESCAPE, 10},
    {"\\U1", INVALID_ESCAPE, 3},
    {"\\uD", INCOMPLETE_ESCAPE, 3},
    {"\\uD8", INVALID_ESCAPE, 4},
    {"\\uD800", INVALID_ESCAPE, 6},
  };
  bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
  valid[SIMPLE_ESCAPE] = true;
  valid[BYTE_ESCAPE] = true;
  valid[SHORT_ESCAPE] = true;
  valid[LONG_ESCAPE] = true;
  valid[INVALID_ESCAPE] = true;
  valid[INCOMPLETE_ESCAPE] = true;
  for (unsigned i = 0; i < COUNT(cases); i++) {
    Scanner scanner = {.indent = -1, .mode = DOUBLE};
    int32_t source[MAX_ESCAPE_CHARACTERS];
    const size_t length = strlen(cases[i].source);
    assert(length <= MAX_ESCAPE_CHARACTERS);
    for (size_t j = 0; j < length; j++) source[j] = cases[i].source[j];
    Input value = input(source, (uint32_t)length);
    assert(
      tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
    );
    assert(value.lexer.result_symbol == cases[i].token);
    assert(value.marked == cases[i].end);
  }
}

static void test_scalar_endings_converge_after_different_indentation(void) {
  const struct {
    enum Mode mode;
    enum Token token;
    bool boundary;
  } cases[] = {
    {PLAIN, PLAIN_END, false},
    {SINGLE, INCOMPLETE_QUOTE_CLOSE, false},
    {DOUBLE, INCOMPLETE_QUOTE_CLOSE, false},
    {BLOCK_BODY, BLOCK_SCALAR_END, false},
    {SINGLE, MISSING_QUOTE_CLOSE, true},
    {DOUBLE, MISSING_QUOTE_CLOSE, true},
    {BLOCK_BODY, BLOCK_SCALAR_END, true},
  };
  const struct {
    unsigned indentation;
    unsigned layout_lines;
    bool layout_flags;
  } histories[] = {{2, 1, false}, {3, 2, true}};
  enum { HISTORY_COUNT = sizeof(histories) / sizeof(histories[0]) };
  for (unsigned i = 0; i < COUNT(cases); i++) {
    char bytes[HISTORY_COUNT][TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
    unsigned sizes[HISTORY_COUNT];
    for (unsigned history = 0; history < HISTORY_COUNT; history++) {
      Scanner scanner = {
        .mode = cases[i].mode,
        .indent = 0,
        .scalar_spaces = histories[history].indentation,
        .scalar_tab = histories[history].layout_flags,
        .quote_line_empty = histories[history].layout_flags,
        .block_indent = histories[history].indentation,
        .block_explicit_indent = histories[history].layout_flags,
        .header_separated = histories[history].layout_flags,
        .block_leading = histories[history].layout_flags,
        .block_empty = histories[history].layout_flags,
        .block_layout_lines = histories[history].layout_lines,
        .marker_eof = histories[history].layout_flags,
        .boundary = cases[i].boundary ? DOCUMENT_START_LINE : NO_BOUNDARY,
        .boundary_checked = true,
        .eof_continuation = true,
      };
      const int32_t marker[] = {'-', '-', '-', '\n'};
      Input value = input(marker, cases[i].boundary ? COUNT(marker) : 0);
      bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
      valid[cases[i].token] = true;
      assert(
        tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
      );
      assert(value.lexer.result_symbol == cases[i].token && value.marked == 0);
      assert(scanner.eof_continuation);
      sizes[history] =
        tree_sitter_yaml_external_scanner_serialize(&scanner, bytes[history]);
    }
    assert(sizes[0] == sizes[1]);
    assert(memcmp(bytes[0], bytes[1], sizes[0]) == 0);
  }
}

static void test_completed_block_value_contexts_serialize_identically(void) {
  enum { MAX_SOURCE_CHARACTERS = 4 };
  const struct {
    const char *source;
    enum Token token;
    enum Boundary boundary;
    uint32_t column;
  } cases[] = {
    {"x", PLAIN_START, NO_BOUNDARY, 0},
    {"'x'", SINGLE_START, NO_BOUNDARY, 0},
    {"\"x\"", DOUBLE_START, NO_BOUNDARY, 0},
    {"[]", FLOW_SEQUENCE_START, NO_BOUNDARY, 0},
    {"{}", FLOW_MAPPING_START, NO_BOUNDARY, 0},
    {"|\n", LITERAL_START, NO_BOUNDARY, 0},
    {">\n", FOLDED_START, NO_BOUNDARY, 0},
    {"*a", ALIAS_START, NO_BOUNDARY, 0},
    {"a: b", MAPPING_START, NO_BOUNDARY, 0},
    {"- b", SEQUENCE_START, NO_BOUNDARY, 0},
    {"a: b", INDENT, NO_BOUNDARY, 2},
    {"x", IMPLICIT_KEY_START, NO_BOUNDARY, 0},
    {"", EMPTY_BLOCK_NODE, NO_BOUNDARY, 0},
    {"", EMPTY_PROPERTIES_END, NO_BOUNDARY, 0},
    {"x", DOCUMENT_OPEN, NO_BOUNDARY, 0},
    {"", DOCUMENT_CLOSE, NO_BOUNDARY, 0},
    {"---\n", DOCUMENT_START, DOCUMENT_START_LINE, 0},
    {"...\n", DOCUMENT_END, DOCUMENT_END_LINE, 0},
    {"", END_OF_FILE, NO_BOUNDARY, 0},
  };
  for (unsigned i = 0; i < COUNT(cases); i++) {
    char bytes[2][TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
    unsigned sizes[2];
    for (unsigned history = 0; history < 2; history++) {
      Scanner scanner = {
        .indent = 0,
        .column = cases[i].column,
        .separated = true,
        .boundary = cases[i].boundary,
        .boundary_checked = true,
        .block_out = history != 0,
      };
      int32_t source[MAX_SOURCE_CHARACTERS];
      uint32_t length = (uint32_t)strlen(cases[i].source);
      assert(length <= MAX_SOURCE_CHARACTERS);
      for (uint32_t j = 0; j < length; j++) source[j] = cases[i].source[j];
      Input value = input(source, length);
      bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
      valid[cases[i].token] = true;
      assert(
        tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
      );
      assert(value.lexer.result_symbol == cases[i].token);
      assert(!scanner.block_out);
      sizes[history] =
        tree_sitter_yaml_external_scanner_serialize(&scanner, bytes[history]);
    }
    assert(sizes[0] == sizes[1]);
    assert(memcmp(bytes[0], bytes[1], sizes[0]) == 0);
  }
}

static void test_finished_constructs_converge_to_identical_states(void) {
  enum { MAX_SOURCE_CHARACTERS = 6, MAX_TOKENS = 12 };
  typedef struct {
    bool line;
    uint32_t flow, column;
    const char *source;
    unsigned token_count;
    enum Token tokens[MAX_TOKENS];
  } History;
  const History histories[][2] = {
    {
      {true, 0, 0, "\n", 2, {LINE_CONTEXT, LINE_BREAK}},
      {true,
        0,
        0,
        "#x\n",
        6,
        {LINE_CONTEXT,
          COMMENT_START,
          COMMENT_MARKER,
          COMMENT_TEXT,
          COMMENT_END,
          LINE_BREAK}},
    },
    {
      {true,
        0,
        0,
        "\"a\n",
        5,
        {LINE_CONTEXT,
          DOUBLE_START,
          DOUBLE_OPEN,
          SCALAR_TEXT,
          SCALAR_LINE_BREAK}},
      {true,
        0,
        0,
        "  \"a\n",
        8,
        {LINE_CONTEXT,
          LINE_PREFIX_START,
          INDENTATION,
          LINE_PREFIX_END,
          DOUBLE_START,
          DOUBLE_OPEN,
          SCALAR_TEXT,
          SCALAR_LINE_BREAK}},
    },
    {
      {true,
        0,
        0,
        "|\n",
        4,
        {LINE_CONTEXT, LITERAL_START, LITERAL_INDICATOR, BLOCK_HEADER_BREAK}},
      {true,
        0,
        0,
        "> \n",
        5,
        {LINE_CONTEXT,
          FOLDED_START,
          FOLDED_INDICATOR,
          SEPARATION,
          BLOCK_HEADER_BREAK}},
    },
    {
      {true,
        0,
        0,
        "\"\n xx",
        6,
        {LINE_CONTEXT,
          DOUBLE_START,
          DOUBLE_OPEN,
          SCALAR_LINE_BREAK,
          SCALAR_LINE_PREFIX,
          SCALAR_TEXT}},
      {true,
        0,
        0,
        "\"\n \tx",
        6,
        {LINE_CONTEXT,
          DOUBLE_START,
          DOUBLE_OPEN,
          SCALAR_LINE_BREAK,
          SCALAR_LINE_PREFIX,
          SCALAR_TEXT}},
    },
    {
      {true,
        0,
        0,
        "a\n bb",
        7,
        {LINE_CONTEXT,
          PLAIN_START,
          SCALAR_TEXT,
          PLAIN_CONTINUE,
          SCALAR_LINE_BREAK,
          SCALAR_LINE_PREFIX,
          SCALAR_TEXT}},
      {true,
        0,
        0,
        "a\n  b",
        7,
        {LINE_CONTEXT,
          PLAIN_START,
          SCALAR_TEXT,
          PLAIN_CONTINUE,
          SCALAR_LINE_BREAK,
          SCALAR_LINE_PREFIX,
          SCALAR_TEXT}},
    },
    {
      {true,
        0,
        0,
        "%R\n",
        8,
        {BOUNDARY_CHECK,
          LINE_CONTEXT,
          RESERVED_DIRECTIVE_START,
          DIRECTIVE_INDICATOR,
          DIRECTIVE_NAME,
          DIRECTIVE_NAME_END,
          DIRECTIVE_END,
          LINE_BREAK}},
      {true,
        0,
        0,
        "%YAML\n",
        9,
        {BOUNDARY_CHECK,
          LINE_CONTEXT,
          YAML_DIRECTIVE_START,
          DIRECTIVE_INDICATOR,
          DIRECTIVE_NAME,
          DIRECTIVE_NAME_END,
          MISSING_YAML_VERSION,
          DIRECTIVE_END,
          LINE_BREAK}},
    },
    {
      {true,
        0,
        0,
        "a:\n",
        11,
        {LINE_CONTEXT,
          INDENT,
          MAPPING_START,
          PAIR_START,
          IMPLICIT_KEY_START,
          PLAIN_START,
          SCALAR_TEXT,
          PLAIN_END,
          KEY_END,
          VALUE_INDICATOR,
          LINE_BREAK}},
      {true,
        0,
        0,
        ":\n",
        6,
        {LINE_CONTEXT,
          INDENT,
          MAPPING_START,
          PAIR_START,
          VALUE_INDICATOR,
          LINE_BREAK}},
    },
    {
      {false, 1, 3, ",", 1, {FLOW_SEPARATOR}},
      {false,
        1,
        0,
        "\"q\",",
        4,
        {DOUBLE_OPEN, SCALAR_TEXT, QUOTE_CLOSE, FLOW_SEPARATOR}},
    },
    {
      {false, 1, 3, "[", 2, {MISSING_FLOW_SEPARATOR, FLOW_SEQUENCE_OPEN}},
      {false,
        1,
        0,
        "\"q\"[",
        5,
        {DOUBLE_OPEN,
          SCALAR_TEXT,
          QUOTE_CLOSE,
          MISSING_FLOW_SEPARATOR,
          FLOW_SEQUENCE_OPEN}},
    },
  };
  static const enum Token co_valid[][2] = {
    {YAML_DIRECTIVE_START, RESERVED_DIRECTIVE_START},
    {VALUE_INDICATOR, MISSING_VALUE_INDICATOR},
  };
  for (unsigned i = 0; i < COUNT(histories); i++) {
    char bytes[2][TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
    unsigned sizes[2];
    for (unsigned history = 0; history < 2; history++) {
      const History *h = &histories[i][history];
      Scanner scanner;
      reset_scanner(&scanner);
      scanner.line = h->line;
      scanner.flow = h->flow;
      scanner.column = h->column;
      int32_t source[MAX_SOURCE_CHARACTERS];
      const uint32_t length = (uint32_t)strlen(h->source);
      assert(length <= MAX_SOURCE_CHARACTERS);
      for (uint32_t j = 0; j < length; j++) source[j] = h->source[j];
      uint32_t start = 0;
      for (unsigned j = 0; j < h->token_count; j++) {
        Input value = input(source + start, length - start);
        bool valid[TOKEN_COUNT] = {LAYOUT_TOKENS};
        valid[h->tokens[j]] = true;
        for (unsigned k = 0; k < COUNT(co_valid); k++)
          if (h->tokens[j] == co_valid[k][0]) valid[co_valid[k][1]] = true;
        assert(
          tree_sitter_yaml_external_scanner_scan(&scanner, &value.lexer, valid)
        );
        assert(value.lexer.result_symbol == h->tokens[j]);
        start += value.marked;
      }
      assert(start == length);
      sizes[history] =
        tree_sitter_yaml_external_scanner_serialize(&scanner, bytes[history]);
    }
    assert(sizes[0] == sizes[1]);
    assert(memcmp(bytes[0], bytes[1], sizes[0]) == 0);
  }
}

int main(void) {
  test_creation_and_destruction_preserve_allocator_ownership();
  test_flow_stack_rejects_capacity_overflow();
#ifdef TREE_SITTER_REUSE_ALLOCATOR
  test_failed_creation_allows_every_scanner_callback();
  test_failed_flow_growth_preserves_existing_storage();
  test_failed_key_lookahead_releases_storage_and_preserves_state();
#endif
  test_restored_dedent_matches_original_at_large_depth();
  test_outdent_runs_retain_the_outermost_boundary();
  test_outdent_capacity_preserves_state_and_fits_serialization();
  test_failed_scan_preserves_serialized_state();
  test_error_recovery_refuses_all_tokens_without_changing_state();
  test_lookahead_does_not_extend_missing_issue_range();
  test_flow_entry_start_does_not_scan_collection_body();
  test_flow_layout_lookahead_follows_only_node_ends();
  test_block_key_lookahead_survives_indentation_and_restoration();
  test_deep_mismatched_key_lookahead_releases_its_storage();
  test_all_state_fields_survive_restoration();
  test_integer_boundaries_survive_restoration_and_reject_truncation();
  test_mapping_context_does_not_depend_on_whether_a_pair_may_start();
  test_text_after_a_node_does_not_change_the_state_inside_it();
  test_unicode_escape_boundaries_preserve_tokens_and_ranges();
  test_scalar_endings_converge_after_different_indentation();
  test_completed_block_value_contexts_serialize_identically();
  test_finished_constructs_converge_to_identical_states();
  puts("scanner state, progress, and ranges passed");
  return 0;
}
