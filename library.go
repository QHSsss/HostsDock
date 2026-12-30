package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"unicode"
	"unicode/utf8"

	"github.com/QHSsss/HostsDock/internal/hosts"
	"golang.org/x/text/encoding/simplifiedchinese"
)

type Profile struct {
	ID      string `json:"id"`
	Name    string `json:"name"`
	Color   string `json:"color"`
	Content string `json:"content"`
}

type Library struct {
	Profiles []Profile `json:"profiles"`
	Revision string    `json:"revision"`
}

func checkProfiles(items []Profile) error {
	if len(items) == 0 || items[0].ID != "common" {
		return errors.New("缺少公共规则")
	}
	ids, names := map[string]bool{}, map[string]bool{}
	for i, p := range items {
		name := strings.TrimSpace(p.Name)
		if !hosts.ValidID(p.ID) || ids[p.ID] {
			return errors.New("配置编号无效或重复")
		}
		if name == "" || utf8.RuneCountInString(name) > 60 || name != p.Name || strings.IndexFunc(name, unicode.IsControl) >= 0 {
			return errors.New("配置名称应为 1 至 60 个字符，不能含有控制字符")
		}
		if (i == 0 && name != "公共规则") || names[strings.ToLower(name)] {
			return errors.New("配置名称已存在，请更换名称")
		}
		switch p.Color {
		case "blue", "jade", "orange", "violet", "rose", "slate":
		default:
			return errors.New("未知的配置颜色")
		}
		if len(p.Content) > hosts.MaxRules || strings.IndexByte(p.Content, 0) >= 0 {
			return errors.New("单个配置不能超过 1 MB 或包含空字符")
		}
		ids[p.ID], names[strings.ToLower(name)] = true, true
	}
	return nil
}

func (lib Library) find(id string) (Profile, bool) {
	for _, p := range lib.Profiles {
		if p.ID == id {
			return p, true
		}
	}
	return Profile{}, false
}

func (lib Library) rules(id string) (string, error) {
	if id == "" {
		return "", nil
	}
	p, ok := lib.find(id)
	if !ok {
		return "", errors.New("该配置已不存在，请刷新配置列表")
	}
	common := strings.TrimRight(hosts.Normalise(lib.Profiles[0].Content), "\n")
	if id == "common" {
		return common, nil
	}
	body := strings.TrimRight(hosts.Normalise(p.Content), "\n")
	if common == "" {
		return body, nil
	}
	if body == "" {
		return common, nil
	}
	return common + "\n\n" + body, nil
}

// 每次保存以同目录临时文件整体替换，配置顺序和内容不会落入两个不同版本。
func saveBytes(path string, data []byte) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".hostsdock-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = f.Write(data)
	if err == nil {
		err = f.Sync()
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}

func writeProfiles(path string, profiles []Profile) (Library, error) {
	if err := checkProfiles(profiles); err != nil {
		return Library{}, err
	}
	data, err := json.MarshalIndent(profiles, "", "  ")
	if err != nil {
		return Library{}, err
	}
	if len(data) > 32<<20 {
		return Library{}, errors.New("本地配置库不能超过 32 MB")
	}
	if err = saveBytes(path, data); err != nil {
		return Library{}, err
	}
	return Library{profiles, hosts.Digest(data)}, nil
}

func loadLibrary(path string) (Library, error) {
	data, err := hosts.Read(path, 32<<20)
	if errors.Is(err, os.ErrNotExist) {
		return writeProfiles(path, []Profile{
			{"common", "公共规则", "slate", "# 公共规则会与所选环境一同应用\n"},
			{randomID(), "本地开发", "blue", "# 本地开发 · 示例域名可直接替换\n127.0.0.1    app.example.test    api.example.test\n127.0.0.1    static.example.test\n\n# 选中多行，按 Ctrl + / 批量注释\n# 127.0.0.1    debug.example.test\n"},
			{randomID(), "测试环境", "jade", "# 测试环境 · 请将示例地址改为实际地址\n192.0.2.10    app.example.test    api.example.test\n192.0.2.10    static.example.test\n"},
		})
	}
	if err != nil {
		return Library{}, err
	}
	var profiles []Profile
	if err = json.Unmarshal(data, &profiles); err != nil {
		return Library{}, fmt.Errorf("无法读取配置库，原文件已保留：%w", err)
	}
	if err = checkProfiles(profiles); err != nil {
		return Library{}, err
	}
	return Library{profiles, hosts.Digest(data)}, nil
}

func importText(data []byte) (string, error) {
	data = bytes.TrimPrefix(data, []byte("\xef\xbb\xbf"))
	if !utf8.Valid(data) {
		// 旧版中文编辑器常用 GBK；无法无损解码时禁止把乱码写回配置。
		converted, err := simplifiedchinese.GBK.NewDecoder().Bytes(data)
		if err != nil || bytes.Contains(converted, []byte("\ufffd")) {
			return "", errors.New("无法识别文本编码，请另存为 UTF-8 后导入")
		}
		data = converted
	}
	if bytes.IndexByte(data, 0) >= 0 || len(data) > hosts.MaxRules {
		return "", errors.New("请选择 1 MB 以内的纯文本配置")
	}
	if len(bytes.TrimSpace(data)) == 0 {
		return "", errors.New("没有可导入的内容")
	}
	return hosts.Normalise(string(data)), nil
}
