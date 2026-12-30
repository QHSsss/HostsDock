package hosts

import (
	"bytes"
	"errors"
	"strings"
	"testing"
)

const testID = "a12345678901234567890123"
const sample = "# 环境\n192.0.2.10 app.example.test api.example.test # 测试"

func TestSwitchAndDisablePreserveBase(t *testing.T) {
	for name, original := range map[string]string{
		"empty":          "",
		"bom":            "\ufeff# 原始注释\r\n127.0.0.1 localhost\r\n",
		"no-eol":         "# local\n127.0.0.1 localhost",
		"no-eol-windows": "127.0.0.1 localhost",
		"space":          " \n\n\n",
		"legacy":         "# \xd6\xd0\xce\xc4\r\n",
	} {
		t.Run(name, func(t *testing.T) {
			data := []byte(original)
			for _, text := range []string{sample, "192.0.2.11 app.example.test\n::1 local.example.test", ""} {
				doc, err := Parse(data)
				if err != nil {
					t.Fatal(err)
				}
				if string(doc.Base) != original {
					t.Fatalf("original content changed: %q", doc.Base)
				}
				id := testID
				if text == "" {
					id = ""
				}
				data, err = doc.Render(Change{Revision: doc.Revision, Target: id, Content: text})
				if err != nil {
					t.Fatal(err)
				}
				result, err := Parse(data)
				if err != nil || result.Content != text || result.Active != id || string(result.Base) != original {
					t.Fatalf("round trip failed: %+v %v", result, err)
				}
			}
			if !bytes.Equal(data, []byte(original)) {
				t.Fatal("disable did not restore original bytes")
			}
		})
	}
}

func TestWholeSwitchUsesOnlyRequestedRules(t *testing.T) {
	doc, err := Parse([]byte("192.0.2.197 APP.example.test legacy.test\n# outside\n"))
	if err != nil {
		t.Fatal(err)
	}
	next := Change{Revision: doc.Revision, Target: testID, Content: "127.0.0.1 shared.test\n\n" + sample, Replace: true}
	raw, err := doc.Render(next)
	if err != nil {
		t.Fatal(err)
	}
	active, err := Parse(raw)
	if err != nil || !active.Whole || active.Active != testID || len(active.Base) != 0 || active.Content != next.Content {
		t.Fatalf("incomplete switch: %+v %v", active, err)
	}
	if _, err = active.Render(Change{Revision: active.Revision}); err == nil {
		t.Fatal("disabled without the original file")
	}
	common := "127.0.0.1 conflict.test"
	next.Common, next.Content = &common, "192.0.2.1 conflict.test"
	if _, err = doc.Render(next); err == nil || !strings.Contains(err.Error(), "公共规则第 1 行和当前环境第 1 行") {
		t.Fatalf("conflicting new rules accepted: %v", err)
	}
	if _, err = doc.Render(Change{Revision: doc.Revision, Replace: true, Full: []byte{}}); err == nil {
		t.Fatal("combined replacement and restore accepted")
	}
	if _, err = Parse([]byte(start + testID + " 0 unknown\n" + sample + "\n" + end + "\n")); err == nil {
		t.Fatal("unknown mode accepted")
	}
}

func TestThirdPartyAppend(t *testing.T) {
	doc, _ := Parse([]byte("# outside"))
	b, err := doc.Render(Change{Revision: doc.Revision, Target: testID, Content: sample})
	if err != nil {
		t.Fatal(err)
	}
	modified := append(b, []byte("# appended\r\n")...)
	next, err := Parse(modified)
	if err != nil || string(next.Base) != "# outside\r\n# appended\r\n" {
		t.Fatalf("append lost: %q %v", next.Base, err)
	}
	if _, err = next.Render(Change{Revision: doc.Revision}); !errors.Is(err, ErrChanged) {
		t.Fatal("stale preview accepted")
	}
}

func TestRenderedCommonGap(t *testing.T) {
	for _, base := range []string{"", "# original\n"} {
		doc, _ := Parse([]byte(base))
		for _, common := range []string{"", "# 公共", "127.0.0.1 shared.test\n\n"} {
			raw, err := doc.Render(Change{Revision: doc.Revision, Target: testID, Content: sample, Common: &common})
			if err != nil {
				t.Fatal(err)
			}
			content := strings.TrimRight(common, "\n")
			expected := divider + "\n" + sample
			if content != "" {
				expected = content + "\n\n" + expected
			}
			if !strings.Contains(Normalise(string(raw)), testID+" 0\n"+expected+"\n"+end) {
				t.Fatalf("wrong divider spacing: %q", raw)
			}
			parsed, err := Parse(raw)
			if err != nil || parsed.Common == nil || *parsed.Common != content || parsed.MissingGap || parsed.Content != sample {
				t.Fatalf("gap affected rules: %+v %v", parsed, err)
			}
		}
	}
}

func TestUpdateCommonPreservesLiveBytes(t *testing.T) {
	prefix := "\ufeff# 原有内容\r\n" + start + testID + " 0 full\r\n"
	suffix := divider + "\r\n# 本地\n\n192.0.2.19 app.test  \r\n" + end + "\n# added later"
	for _, common := range []string{"", "# 新规则\n127.0.0.1 shared.test", "# 仅注释"} {
		doc, err := Parse([]byte(prefix + "127.0.0.1 old.test\r\n" + suffix))
		if err != nil {
			t.Fatal(err)
		}
		raw, old, err := doc.UpdateCommon(common, "192.0.2.99 saved.test")
		if err != nil || old != "127.0.0.1 old.test" {
			t.Fatalf("common preview: %q %v", old, err)
		}
		middle := ""
		if common != "" {
			middle = strings.ReplaceAll(common, "\n", "\r\n") + "\r\n\r\n"
		}
		if string(raw) != prefix+middle+suffix {
			t.Fatalf("changed bytes outside public rules: %q", raw)
		}
	}
	doc, _ := Parse([]byte(prefix + suffix))
	if _, _, err := doc.UpdateCommon("127.0.0.1 APP.TEST", ""); err == nil || !strings.Contains(err.Error(), "当前环境第 3 行") {
		t.Fatalf("missed live conflict: %v", err)
	}
	if _, _, err := doc.UpdateCommon("127.0.0.1 safe.test\n"+divider, ""); err == nil {
		t.Fatal("accepted a user-supplied separator")
	}
	if _, err := Parse([]byte(prefix + divider + "\n" + suffix)); err == nil {
		t.Fatal("accepted duplicate separators")
	}
}

func TestUpdateLegacyCommonRequiresExactEnvironment(t *testing.T) {
	prefix := start + testID + " 0 full\r\n"
	environment := "# dev\n\n192.0.2.2 app.test\r\n" + end + "\r\n"
	for _, old := range []string{"", "# 原有\n\n127.0.0.1 old.test\r\n\r\n"} {
		doc, err := Parse([]byte(prefix + old + environment))
		if err != nil {
			t.Fatal(err)
		}
		for _, mismatch := range []string{"", "192.0.2.99 changed.test"} {
			if raw, _, err := doc.UpdateCommon("127.0.0.1 new.test", mismatch); err == nil || raw != nil {
				t.Fatal("rewrote ambiguous legacy content")
			}
		}
		data, before, err := doc.UpdateCommon("127.0.0.1 new.test", "# dev\r\n\r\n192.0.2.2 app.test\n")
		if err != nil || before != strings.TrimRight(Normalise(old), "\n") || string(data) != prefix+"127.0.0.1 new.test\r\n\r\n"+divider+"\r\n"+environment {
			t.Fatalf("legacy migration: %q %q %v", before, data, err)
		}
	}
}

func TestMalformedMarkersAreNotRewritten(t *testing.T) {
	marker := start + testID + " 0\n"
	pair := marker + sample + "\n" + end + "\n"
	for _, bad := range []string{marker, end, pair + pair, marker + marker + end, marker + end + "other", start + "../x 0\n" + end, "\xff\xfe#\x00"} {
		if _, err := Parse([]byte(bad)); err == nil {
			t.Errorf("accepted invalid document: %q", bad)
		}
	}
}

func TestValidate(t *testing.T) {
	for _, input := range []string{sample, "127.0.0.1 app.test\n::1 app.test", "192.0.2.10 a.test. A.TEST\n# disabled", "::1 localhost # xxx"} {
		if err := validate(nil, input, 0); err != nil {
			t.Error(err)
		}
	}
	for _, bad := range []string{"# comment", "127.0.0.1", "noip example.test", "0.0.0.0 x.test:80", "127.0.0.1 https://example.test", "127.0.0.1 a..b", "::1%eth0 test", "127.0.0.1 x\n" + end, "127.0.0.1 x\x00.test", "192.0.2.1 x.test\n192.0.2.2 X.TEST."} {
		if err := validate(nil, bad, 0); err == nil {
			t.Errorf("bad rules accepted: %q", bad)
		}
	}
	if err := validate([]byte("# outside\n127.0.0.1 a.test b.test\n127.0.0.2 b.test\n"), "127.0.0.2 B.TEST", 0); err == nil || !strings.Contains(err.Error(), "第 2 行") {
		t.Errorf("missing conflict location: %v", err)
	}
}
