package hosts

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"

	"golang.org/x/sys/windows"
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

func TestWindowsReplacementWithSharedReader(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "hosts")
	base := []byte("# 原有配置\r\n127.0.0.1 sample.test")
	if err := os.WriteFile(path, base, 0600); err != nil {
		t.Fatal(err)
	}
	// 模拟常驻读取程序允许读写、拒绝重命名。普通替换会得到共享冲突。
	reader, err := windows.CreateFile(windows.StringToUTF16Ptr(path), windows.GENERIC_READ,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE, nil, windows.OPEN_EXISTING, 0, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer windows.CloseHandle(reader)
	change := Change{Revision: Digest(base), Target: testID, Content: sample}
	if err = replaceRules(path, change); err != nil {
		t.Fatal(err)
	}
	if err = replaceRules(path, change); !errors.Is(err, ErrChanged) {
		t.Fatalf("stale write: %v", err)
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	doc, err := Parse(raw)
	if err != nil || doc.Active != testID || doc.Content != sample || string(doc.Base) != string(base) {
		t.Fatalf("bad managed block: %+v %v", doc, err)
	}
	if err = replaceRules(path, Change{Revision: doc.Revision}); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(path); err != nil || string(got) != string(base) {
		t.Fatalf("disable left trailing bytes: %q %v", got, err)
	}
	if err = replaceRules(path, Change{Revision: Digest(base), Full: []byte{}}); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(path); err != nil || len(got) != 0 {
		t.Fatalf("empty restore: %q %v", got, err)
	}
	if files, err := os.ReadDir(dir); err != nil || len(files) != 1 {
		t.Fatalf("unremoved temporary files: %v %v", files, err)
	}
}

func TestWholeSwitchAfterConsentPacket(t *testing.T) {
	path := filepath.Join(t.TempDir(), "hosts")
	original := []byte("192.0.2.197 app.example.test old.test\n")
	if err := os.WriteFile(path, original, 0600); err != nil {
		t.Fatal(err)
	}
	// 授权进程按收到的数据重新渲染，整份替换标志不能在传输时丢失。
	packet, err := json.Marshal(Change{Revision: Digest(original), Target: testID, Content: sample, Replace: true})
	if err != nil {
		t.Fatal(err)
	}
	var change Change
	if err = json.Unmarshal(packet, &change); err != nil {
		t.Fatal(err)
	}
	if err = replaceRules(path, change); err != nil {
		t.Fatal(err)
	}
	data, err := Read(path, MaxFile)
	if err != nil {
		t.Fatal(err)
	}
	after, err := Parse(data)
	if err != nil || !after.Whole || len(after.Base) != 0 || after.Content != sample {
		t.Fatalf("unexpected replacement: %+v %v", after, err)
	}
}

func TestWindowsReaderDenyingWrites(t *testing.T) {
	path := filepath.Join(t.TempDir(), "hosts")
	base := []byte("# original\n")
	if err := os.WriteFile(path, base, 0600); err != nil {
		t.Fatal(err)
	}
	reader, err := windows.CreateFile(windows.StringToUTF16Ptr(path), windows.GENERIC_READ,
		windows.FILE_SHARE_READ, nil, windows.OPEN_EXISTING, 0, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer windows.CloseHandle(reader)
	err = replaceRules(path, Change{Revision: Digest(base), Target: testID, Content: sample})
	if err == nil || !strings.Contains(err.Error(), "占用") {
		t.Fatalf("expected an actionable sharing error: %v", err)
	}
	if got, err := os.ReadFile(path); err != nil || string(got) != string(base) {
		t.Fatalf("locked file changed: %q %v", got, err)
	}
}

func TestSharedHostsRechecksIdentityAndContent(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "hosts")
	original := []byte("# original")
	if err := os.WriteFile(path, original, 0600); err != nil {
		t.Fatal(err)
	}
	info, err := os.Stat(path)
	if err != nil {
		t.Fatal(err)
	}
	// 重新打开时，拒绝内容相同的另一个文件，也拒绝同一文件上的新内容。
	for _, c := range []struct {
		path string
		raw  []byte
	}{{filepath.Join(dir, "other"), original}, {path, []byte("# changed")}} {
		if err := os.WriteFile(c.path, c.raw, 0600); err != nil {
			t.Fatal(err)
		}
		err = updateSharedHosts(c.path, windows.StringToUTF16Ptr(c.path), info, original, []byte("# next"))
		if !errors.Is(err, ErrChanged) {
			t.Fatalf("stale file accepted: %v", err)
		}
		if got, err := os.ReadFile(c.path); err != nil || string(got) != string(c.raw) {
			t.Fatalf("stale file was changed: %q %v", got, err)
		}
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
