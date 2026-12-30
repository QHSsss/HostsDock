package hosts

import (
	"errors"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
)

func TestWindowsReplacementAndStaleWrite(t *testing.T) {
	path := filepath.Join(t.TempDir(), "hosts")
	const base = "# 已有规则\r\n127.0.0.1 localhost"
	if err := os.WriteFile(path, []byte(base), 0600); err != nil {
		t.Fatal(err)
	}
	change := Change{Revision: Digest([]byte(base)), Target: testID, Content: sample}
	if err := replaceRules(path, change); err != nil {
		t.Fatal(err)
	}
	if err := replaceRules(path, change); !errors.Is(err, ErrChanged) {
		t.Fatalf("stale write: %v", err)
	}
	raw, err := Read(path, MaxFile)
	if err != nil {
		t.Fatal(err)
	}
	doc, err := Parse(raw)
	if err != nil || doc.Active != testID || doc.Content != sample {
		t.Fatalf("unexpected managed block: %v %v", doc, err)
	}
	if err = replaceRules(path, Change{Revision: doc.Revision}); err != nil {
		t.Fatal(err)
	}
	restored, err := Read(path, MaxFile)
	if err != nil || string(restored) != base {
		t.Fatalf("bad path or contents: %q %v", restored, err)
	}
}

func TestRejectsReadOnlyAndLinkedTargets(t *testing.T) {
	path := filepath.Join(t.TempDir(), "hosts")
	data := []byte("# outside\n")
	if err := os.WriteFile(path, data, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(path, 0400); err != nil {
		t.Fatal(err)
	}
	change := Change{Revision: Digest(data), Target: testID, Content: sample}
	if err := replaceRules(path, change); err == nil {
		t.Fatal("read-only file modified")
	}
	if err := os.Chmod(path, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Link(path, path+".copy"); err != nil {
		t.Fatal(err)
	}
	if err := replaceRules(path, change); err == nil {
		t.Fatal("hard link modified")
	}
}

func TestConcurrentChangesOnlyOneWins(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "hosts")
	if err := os.WriteFile(path, nil, 0600); err != nil {
		t.Fatal(err)
	}
	// 多个写入者持有同一个旧版本，只有第一个能完成替换。
	var wg sync.WaitGroup
	var successes atomic.Int32
	for i := range 8 {
		wg.Go(func() {
			if replaceRules(path, Change{Revision: Digest(nil), Target: testID, Content: sample + string(rune('a'+i))}) == nil {
				successes.Add(1)
			}
		})
	}
	wg.Wait()
	if n := successes.Load(); n != 1 {
		t.Fatalf("successful writes = %d", n)
	}
	raw, err := Read(path, MaxFile)
	if err != nil {
		t.Fatal(err)
	}
	doc, err := Parse(raw)
	if err != nil || doc.Active != testID {
		t.Fatalf("corrupt result: %v", err)
	}
	files, err := os.ReadDir(dir)
	if err != nil || len(files) != 1 {
		t.Fatalf("temporary files left behind: %d %v", len(files), err)
	}
}
