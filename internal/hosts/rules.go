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
	divider  = "# --- HostsDock environment"
	end      = "# <<< HostsDock"
)

var (
	ErrChanged   = errors.New("系统 hosts 已被其他程序修改，请刷新后重新核对")
	ErrNoRules   = errors.New("没有可用的域名映射，停用请使用「全部停用」")
	errMarker    = errors.New("系统文件中的 HostsDock 标记不完整或重复，已停止写入，请先检查原文件")
	idPattern    = regexp.MustCompile(`^(?:[a-f0-9]{24}|common)$`)
	labelPattern = regexp.MustCompile(`^[a-zA-Z0-9_](?:[a-zA-Z0-9_-]{0,61}[a-zA-Z0-9_])?$`)
)

type Document struct {
	Base   []byte
	Active string
	// 新格式单独记录公共规则。没有分隔行时，Content 仍是旧版的完整规则。
	Common     *string
	MissingGap bool
	Content    string
	Revision   string
	Whole      bool
	raw        []byte
	body       int
	boundary   int
	bodyEnd    int
}

type Change struct {
	Revision string  `json:"revision"`
	Target   string  `json:"target"`
	Common   *string `json:"common,omitempty"`
	Content  string  `json:"content"`
	// 切换环境时用公共规则和目标环境替换整份文件。仅恢复软件规则时保留外部内容。
	Replace bool `json:"replace,omitempty"`
	// 恢复、停用与公共区更新可携带预览后的原始字节。空切片表示明确恢复为空文件。
	Full []byte `json:"full"`
}

func Digest(data []byte) string {
	sum := sha256.Sum256(data)
	return hex.EncodeToString(sum[:])
}

func ValidID(id string) bool { return idPattern.MatchString(id) }

func Normalise(text string) string {
	return strings.ReplaceAll(strings.ReplaceAll(text, "\r\n", "\n"), "\r", "\n")
}

// 供配置比对和另存使用，不把内部的分隔注释带回编辑器。
func JoinRules(common, environment string) string {
	if common == "" {
		return environment
	}
	if environment == "" {
		return common
	}
	return common + "\n\n" + environment
}

func (doc Document) Rules() string {
	if doc.Common == nil {
		return doc.Content
	}
	return JoinRules(*doc.Common, doc.Content)
}

// 仅移除配对的托管区。原有文件的注释、字节顺序标记、换行和末尾内容保持不变。
func Parse(data []byte) (Document, error) {
	if len(data) > MaxFile || bytes.IndexByte(data, 0) >= 0 {
		return Document{}, errors.New("只支持 8 MB 以内、不含空字符的 hosts 文本")
	}
	doc := Document{Base: data, Revision: Digest(data), raw: data}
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
			// 旧版标记外是原文件，新版整份替换后原文件由本地单独保存。
			if len(fields) == 3 && fields[2] == "full" {
				doc.Whole = true
				fields = fields[:2]
			}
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
			doc.body = body
		} else if line == divider && body >= 0 && finish < 0 {
			if doc.Common != nil || doc.Active == "common" {
				return Document{}, errMarker
			}
			common := strings.TrimSuffix(Normalise(string(data[body:offset])), "\n")
			// 分隔行前的空行只用于排版，不进入公共配置的内容比对。
			doc.MissingGap = common != "" && !strings.HasSuffix(common, "\n")
			common = strings.TrimRight(common, "\n")
			doc.Common, doc.boundary, body = &common, offset, next
		} else if strings.HasPrefix(line, end) {
			if line != end || body < 0 || finish != -1 {
				return Document{}, errMarker
			}
			finish = next
			doc.bodyEnd = offset
			if !utf8.Valid(data[doc.body:offset]) {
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
		if change.Replace || change.Target != "" || change.Content != "" || change.Common != nil {
			return nil, errors.New("整份恢复不能同时指定环境或新规则")
		}
		// 授权进程也要按系统文件的限制校验备份，原有编码与行尾保持不变。
		if _, err := Parse(change.Full); err != nil {
			return nil, err
		}
		return change.Full, nil
	}
	if change.Target == "" && change.Content == "" && change.Common == nil {
		if doc.Whole || change.Replace {
			return nil, errors.New("缺少切换前的原文件，已停止写入")
		}
		return doc.Base, nil
	}
	if !ValidID(change.Target) || len(change.Content) > MaxRules || !utf8.ValidString(change.Content) {
		return nil, errors.New("配置编号、编码或大小无效，合并后的规则不能超过 1 MB")
	}
	content := strings.TrimRight(Normalise(change.Content), "\n")
	// 先去掉旧文件的映射，再校验新规则。公共规则与目标环境之间仍然检查冲突。
	if change.Replace {
		doc.Base = nil
		doc.Whole = true
	}
	if change.Common != nil {
		if change.Target == "common" {
			return nil, errMarker
		}
		common := strings.TrimRight(Normalise(*change.Common), "\n")
		if err := validateEnvironment(doc.Base, common, content); err != nil {
			return nil, err
		}
		content = JoinRules(common, divider+"\n"+content)
	} else if err := validate(doc.Base, content, 0); err != nil {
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
	fmt.Fprintf(&out, "%s%s %d", start, change.Target, extra)
	if doc.Whole {
		out.WriteString(" full")
	}
	out.WriteString(eol)
	out.WriteString(strings.ReplaceAll(content, "\n", eol))
	out.WriteString(eol + end + eol)
	if out.Len() > MaxFile {
		return nil, errors.New("合并后的系统文件超过 8 MB")
	}
	return out.Bytes(), nil
}

// 只替换公共段，直接拼回文件中的环境原文，保留外部修改、混合换行和标记外的内容。
func (doc Document) UpdateCommon(common, savedEnvironment string) ([]byte, string, error) {
	if doc.Active == "" {
		return nil, "", errMarker
	}
	old, until := doc.Content, doc.bodyEnd
	eol := "\n"
	if bytes.HasSuffix(doc.raw[:doc.body], []byte("\r\n")) {
		eol = "\r\n"
	}
	// 旧版可以单独补空行，原有规则和混合换行逐字节保留。
	if doc.MissingGap && *doc.Common == common {
		return bytes.Join([][]byte{doc.raw[:doc.boundary], doc.raw[doc.boundary:]}, []byte(eol)), common, nil
	}
	var insert string
	if doc.Active == "common" {
		if err := validate(doc.Base, common, 0); err != nil {
			return nil, old, err
		}
	} else {
		environment := doc.Content
		if doc.Common != nil {
			old, until = *doc.Common, doc.boundary
		} else {
			var err error
			environment = strings.TrimRight(Normalise(savedEnvironment), "\n")
			old, until, err = doc.legacyCommon(environment)
			if err != nil {
				return nil, "", err
			}
			insert = divider + eol
		}
		if err := validateEnvironment(doc.Base, common, environment); err != nil && !errors.Is(err, ErrNoRules) {
			return nil, "", err
		}
	}
	if old == common {
		return nil, "", errors.New("公共规则已是最新内容，无需再次写入")
	}
	if common != "" {
		if doc.Active != "common" {
			insert = eol + insert
		}
		insert = strings.ReplaceAll(common, "\n", eol) + eol + insert
	}
	var out bytes.Buffer
	out.Write(doc.raw[:doc.body])
	out.WriteString(insert)
	out.Write(doc.raw[until:])
	return out.Bytes(), old, nil
}

// 旧版允许两份配置各自包含空行，只认完整的环境后缀，无法确认时禁止猜测。
func (doc Document) legacyCommon(environment string) (string, int, error) {
	ambiguous := errors.New("无法区分旧版公共规则与正在生效的环境，已保留原文件。请核对「当前 hosts」与环境内容后再切换")
	if environment == "" {
		return "", 0, ambiguous
	}
	if doc.Content == environment {
		return "", doc.body, nil
	}
	old, found := strings.CutSuffix(doc.Content, "\n\n"+environment)
	if !found {
		return "", 0, ambiguous
	}
	until := doc.body
	for range strings.Count(old, "\n") + 2 {
		n := bytes.IndexByte(doc.raw[until:doc.bodyEnd], '\n')
		if n < 0 {
			return "", 0, ambiguous
		}
		until += n + 1
	}
	if strings.TrimSuffix(Normalise(string(doc.raw[until:doc.bodyEnd])), "\n") != environment {
		return "", 0, ambiguous
	}
	return old, until, nil
}

func validateEnvironment(base []byte, common, environment string) error {
	combined := JoinRules(common, environment)
	if len(combined) > MaxRules || !utf8.ValidString(combined) {
		return errors.New("配置编码无效或合并后的规则超过 1 MB")
	}
	line := 1
	if common != "" {
		line = strings.Count(common, "\n") + 3
	}
	return validate(base, combined, line)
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
			if !system && (strings.Contains(line, "# >>> HostsDock") || strings.Contains(line, end) || strings.TrimSpace(line) == divider || strings.ContainsRune(line, '\ufeff')) {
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
						return fmt.Errorf("%s的 %s 与系统原有第 %d 行（%s）冲突。如需替换原有规则，请预览「整份文件」", location(prev.line), name, idx+1, ip)
					}
					return fmt.Errorf("%s和%s把 %s 指向不同地址", location(prev.line), location(idx+1), name)
				} else if !system && !ok {
					seen[key] = entry{ip, idx + 1}
				}
			}
		}
	}
	if count == 0 {
		return ErrNoRules
	}
	return nil
}
