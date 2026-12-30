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
