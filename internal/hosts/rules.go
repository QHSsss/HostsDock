package hosts

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"net/netip"
	"regexp"
	"strings"
	"unicode/utf8"
)

const (
	MaxFile  = 8 << 20
	MaxRules = 1 << 20
	start    = "# >>> HostsDock "
	end      = "# <<< HostsDock"
)

var (
	ErrChanged   = errors.New("系统 hosts 已被其他程序修改，请刷新后重新核对")
	errMarker    = errors.New("系统文件中的 HostsDock 标记不完整或重复，已停止写入，请先检查原文件")
	idPattern    = regexp.MustCompile(`^(?:[a-f0-9]{24}|common)$`)
	labelPattern = regexp.MustCompile(`^[a-zA-Z0-9_](?:[a-zA-Z0-9_-]{0,61}[a-zA-Z0-9_])?$`)
)

type Document struct {
	Base     []byte
	Active   string
	Content  string
	Revision string
}

type Change struct {
	Revision string `json:"revision"`
	Target   string `json:"target"`
	Content  string `json:"content"`
	// 只有整份恢复携带原始字节。nil 表示普通切换，空切片表示明确恢复为空文件。
	Full []byte `json:"full"`
	// 只在预览时用来定位两份源配置中的行号，不参与授权进程的写入。
	EnvironmentLine int `json:"-"`
}

func Digest(data []byte) string {
	sum := sha256.Sum256(data)
	return hex.EncodeToString(sum[:])
}

func ValidID(id string) bool { return idPattern.MatchString(id) }

func Normalise(text string) string {
	return strings.ReplaceAll(strings.ReplaceAll(text, "\r\n", "\n"), "\r", "\n")
}

// 仅移除配对的托管区。原有文件的注释、字节顺序标记、换行和末尾内容保持不变。
func Parse(data []byte) (Document, error) {
	if len(data) > MaxFile || bytes.IndexByte(data, 0) >= 0 {
		return Document{}, errors.New("只支持 8 MB 以内、不含空字符的 hosts 文本")
	}
	doc := Document{Base: data, Revision: Digest(data)}
	from, body, finish := -1, -1, -1
	for offset := 0; offset < len(data); {
		next := bytes.IndexByte(data[offset:], '\n')
		if next < 0 {
			next = len(data)
		} else {
			next += offset + 1
		}
		line := strings.TrimSpace(string(data[offset:next]))
		if offset == 0 {
			line = strings.TrimPrefix(line, "\ufeff")
		}
		if strings.HasPrefix(line, "# >>> HostsDock") {
			if from != -1 || !strings.HasPrefix(line, start) {
				return Document{}, errMarker
			}
			fields := strings.Fields(strings.TrimPrefix(line, start))
			if len(fields) != 2 || !ValidID(fields[0]) {
				return Document{}, errMarker
			}
			// 文件原来没有结尾换行时，记住为分隔标记而额外补上的字节数。
			from = offset
			switch fields[1] {
			case "0":
			case "1":
				if from < 1 || data[from-1] != '\n' {
					return Document{}, errMarker
				}
				from--
			case "2":
				if from < 2 || string(data[from-2:from]) != "\r\n" {
					return Document{}, errMarker
				}
				from -= 2
			default:
				return Document{}, errMarker
			}
			doc.Active, body = fields[0], next
		} else if strings.HasPrefix(line, end) {
			if line != end || body < 0 || finish != -1 {
				return Document{}, errMarker
			}
			finish = next
			if !utf8.Valid(data[body:offset]) {
				return Document{}, errors.New("托管区编码已变化，请先检查系统文件")
			}
			doc.Content = strings.TrimSuffix(Normalise(string(data[body:offset])), "\n")
		}
		offset = next
	}
	if from >= 0 {
		if finish < 0 {
			return Document{}, errMarker
		}
		// 其他程序可能在托管区之后追加内容，此时保留分隔换行。
		if finish < len(data) && from > 0 && data[from-1] != '\n' {
			from = bytes.IndexByte(data[from:], '\n') + from + 1
		}
		doc.Base = append(bytes.Clone(data[:from]), data[finish:]...)
	}
	return doc, nil
}

func (doc Document) Render(change Change) ([]byte, error) {
	if change.Revision != doc.Revision {
		return nil, ErrChanged
	}
	if change.Full != nil {
		if change.Target != "" || change.Content != "" {
			return nil, errors.New("整份恢复不能同时指定环境或新规则")
		}
		// 授权进程也要按系统文件的限制校验备份，原有编码与行尾保持不变。
		if _, err := Parse(change.Full); err != nil {
			return nil, err
		}
		return change.Full, nil
	}
	if change.Target == "" && change.Content == "" {
		return doc.Base, nil
	}
	if !ValidID(change.Target) || len(change.Content) > MaxRules || !utf8.ValidString(change.Content) {
		return nil, errors.New("配置编号、编码或大小无效，合并后的规则不能超过 1 MB")
	}
	content := strings.TrimRight(Normalise(change.Content), "\n")
	if err := validate(doc.Base, content, change.EnvironmentLine); err != nil {
		return nil, err
	}
	eol := "\r\n"
	if i := bytes.IndexByte(doc.Base, '\n'); i >= 0 && (i == 0 || doc.Base[i-1] != '\r') {
		eol = "\n"
	}
	var out bytes.Buffer
	out.Write(doc.Base)
	extra := 0
	if len(doc.Base) > 0 && doc.Base[len(doc.Base)-1] != '\n' {
		out.WriteString(eol)
		extra = len(eol)
	}
	fmt.Fprintf(&out, "%s%s %d%s", start, change.Target, extra, eol)
	out.WriteString(strings.ReplaceAll(content, "\n", eol))
	out.WriteString(eol + end + eol)
	if out.Len() > MaxFile {
		return nil, errors.New("合并后的系统文件超过 8 MB")
	}
	return out.Bytes(), nil
}

type entry struct {
	ip   netip.Addr
	line int
}

// 同一名称同时有 IPv4 和 IPv6 是正常双栈配置，只检查同地址族的不同目标。
func validate(base []byte, content string, environmentLine int) error {
	location := func(line int) string {
		if environmentLine == 0 {
			return fmt.Sprintf("第 %d 行", line)
		}
		if line < environmentLine {
			return fmt.Sprintf("公共规则第 %d 行", line)
		}
		return fmt.Sprintf("当前环境第 %d 行", line-environmentLine+1)
	}
	if strings.ContainsRune(content, 0) {
		return errors.New("规则不能包含空字符")
	}
	seen := make(map[string]entry)
	count := 0
	// 先登记待应用的域名，再逐行核对系统文件，避免后面的同名记录掩盖前面的冲突。
	for _, system := range []bool{false, true} {
		text := content
		if system {
			text = Normalise(strings.TrimPrefix(string(base), "\ufeff"))
		}
		for idx, line := range strings.Split(text, "\n") {
			if !system && (strings.Contains(line, "# >>> HostsDock") || strings.Contains(line, end) || strings.ContainsRune(line, '\ufeff')) {
				return fmt.Errorf("%s包含保留标记，请移除后再应用", location(idx+1))
			}
			fields, _, _ := strings.Cut(line, "#")
			parts := strings.Fields(fields)
			if len(parts) == 0 {
				continue
			}
			ip, err := netip.ParseAddr(parts[0])
			if err != nil || ip.Zone() != "" || len(parts) < 2 {
				if system {
					continue
				}
				return fmt.Errorf("%s需要有效的 IP 地址和至少一个域名", location(idx+1))
			}
			for _, alias := range parts[1:] {
				name := strings.TrimSuffix(strings.ToLower(alias), ".")
				if !system {
					if len(name) > 253 {
						return fmt.Errorf("%s的域名过长", location(idx+1))
					}
					for _, label := range strings.Split(name, ".") {
						if !labelPattern.MatchString(label) {
							return fmt.Errorf("%s的域名「%.80s」无效，请去掉协议、端口或路径", location(idx+1), alias)
						}
					}
					count++
				}
				key := name
				if ip.Is6() {
					key = "6:" + name
				}
				if prev, ok := seen[key]; ok && prev.ip != ip {
					if system {
						return fmt.Errorf("%s的 %s 与系统原有第 %d 行（%s）冲突，请先停用原配置", location(prev.line), name, idx+1, ip)
					}
					return fmt.Errorf("%s和%s把 %s 指向不同地址", location(prev.line), location(idx+1), name)
				} else if !system && !ok {
					seen[key] = entry{ip, idx + 1}
				}
			}
		}
	}
	if count == 0 {
		return errors.New("没有可用的域名映射，停用请使用「全部停用」")
	}
	return nil
}
