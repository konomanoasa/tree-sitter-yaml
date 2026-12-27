[
  (comment_marker)
  (comment_text)
] @comment

[
  (scalar_text)
  (directive_parameter_text)
] @string

[
  (quote_open)
  (quote_close)
] @punctuation.delimiter

[
  (quoted_escape
    !digits)
  (escape_prefix)
  (escape_hex_digits)
  (escaped_quote)
  (escape_indicator)
] @string.escape

[
  (anchor_name)
  (alias_name)
] @label

[
  (tag_handle_name)
  (tag_suffix_text)
  (uri_text)
] @type

[
  (directive_indicator)
  (directive_name)
] @keyword.directive

[
  (yaml_version_text)
  (yaml_version_dot)
  (indentation_indicator)
] @number

[
  (flow_sequence_open)
  (flow_sequence_close)
  (flow_mapping_open)
  (flow_mapping_close)
] @punctuation.bracket

[
  (sequence_indicator)
  (key_indicator)
  (value_indicator)
  (flow_separator)
  (anchor_indicator)
  (alias_indicator)
  (primary_tag_handle)
  (secondary_tag_handle)
  (tag_handle_open)
  (tag_handle_close)
  (tag_indicator)
  (verbatim_tag_open)
  (verbatim_tag_close)
  (non_specific_tag)
] @punctuation.delimiter

[
  (document_start)
  (document_end)
  (literal_indicator)
  (folded_indicator)
  (chomping_indicator)
] @punctuation.special

(_
  key: [
    (plain_scalar
      (scalar_text) @property)
    (single_quoted_scalar
      (scalar_text) @property)
    (double_quoted_scalar
      (scalar_text) @property)
    (literal_scalar
      (_
        (scalar_text) @property))
    (folded_scalar
      (_
        (scalar_text) @property))
    (node_with_properties
      content: [
        (plain_scalar
          (scalar_text) @property)
        (single_quoted_scalar
          (scalar_text) @property)
        (double_quoted_scalar
          (scalar_text) @property)
        (literal_scalar
          (_
            (scalar_text) @property))
        (folded_scalar
          (_
            (scalar_text) @property))
      ])
  ])
