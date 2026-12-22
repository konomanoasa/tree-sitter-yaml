package tree_sitter_yaml_test

import (
	"testing"

	grammar "github.com/konomanoasa/tree-sitter-yaml/bindings/go"
	sitter "github.com/tree-sitter/go-tree-sitter"
)

func TestParsesYAMLMappingWithSequence(t *testing.T) {
	source := []byte("# hello\nkey:\n  - value\n")
	language := sitter.NewLanguage(grammar.Language())
	parser := sitter.NewParser()
	defer parser.Close()
	if err := parser.SetLanguage(language); err != nil {
		t.Fatal(err)
	}
	tree := parser.Parse(source, nil)
	if tree == nil {
		t.Fatal("parser returned no tree")
	}
	defer tree.Close()
	root := tree.RootNode()
	if root.Kind() != "stream" || root.HasError() || root.Utf8Text(source) != string(source) {
		t.Fatalf("expected a complete stream, got %s", root.ToSexp())
	}
}
