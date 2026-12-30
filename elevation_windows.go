package main

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"strings"
	"time"

	"github.com/Microsoft/go-winio"
	"github.com/QHSsss/HostsDock/internal/hosts"
	"golang.org/x/sys/windows"
)

const pipePrefix = `\\.\pipe\HostsDock-`

// 整份备份以 Base64 通过本地管道传输，普通配置的 JSON 转义最多扩大六倍。
const maxPacket = max((hosts.MaxFile+2)/3*4, hosts.MaxRules*6) + 1024

func randomID() string {
	var key [12]byte
	rand.Read(key[:])
	return hex.EncodeToString(key[:])
}

func writeAndFlush(change hosts.Change) (string, error) {
	if err := applyWithConsent(change); err != nil {
		return "", err
	}
	// 缓存刷新失败不回退已经成功写入的配置。
	flush := windows.NewLazySystemDLL("dnsapi.dll").NewProc("DnsFlushResolverCache")
	if flush.Find() == nil {
		if ok, _, _ := flush.Call(); ok != 0 {
			return "", nil
		}
	}
	return "配置已写入，域名解析缓存未刷新", nil
}

// 进程参数只有一次性通道编号和摘要，真实域名不落在命令行中。
func applyWithConsent(change hosts.Change) error {
	if windows.GetCurrentProcessToken().IsElevated() {
		return hosts.WriteSystem(change)
	}
	packet, err := json.Marshal(change)
	if err != nil {
		return err
	}
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	id := randomID()
	user, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return err
	}
	acl := "D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + user.User.Sid.String() + ")"
	listener, err := winio.ListenPipe(pipePrefix+id, &winio.PipeConfig{SecurityDescriptor: acl})
	if err != nil {
		return fmt.Errorf("无法建立授权通道：%w", err)
	}
	defer listener.Close()
	args := "--apply " + id + " " + hosts.Digest(packet)
	err = windows.ShellExecute(0, windows.StringToUTF16Ptr("runas"), windows.StringToUTF16Ptr(exe), windows.StringToUTF16Ptr(args), nil, windows.SW_HIDE)
	if errors.Is(err, windows.ERROR_CANCELLED) {
		return errCancelled
	}
	if err != nil {
		return fmt.Errorf("无法请求管理员权限：%w", err)
	}
	timer := time.AfterFunc(30*time.Second, func() { listener.Close() })
	defer timer.Stop()
	conn, err := listener.Accept()
	if err != nil {
		return errors.New("等待授权进程超时，请刷新后再试")
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(30 * time.Second))
	if err = json.NewEncoder(conn).Encode(json.RawMessage(packet)); err != nil {
		return err
	}
	var result string
	if err = json.NewDecoder(io.LimitReader(conn, 65536)).Decode(&result); err != nil {
		return errors.New("无法确认写入结果，请刷新系统状态")
	}
	if result != "" {
		return errors.New(result)
	}
	return nil
}

var errCancelled = errors.New("已取消授权")

func elevatedWorker(id, digest string) error {
	if len(id) != 24 || !hosts.ValidID(id) || len(digest) != 64 || !windows.GetCurrentProcessToken().IsElevated() {
		return errors.New("无效的授权请求")
	}
	timeout := 15 * time.Second
	conn, err := winio.DialPipe(pipePrefix+id, &timeout)
	if err != nil {
		return err
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(25 * time.Second))
	var packet json.RawMessage
	var change hosts.Change
	if err = json.NewDecoder(io.LimitReader(conn, maxPacket)).Decode(&packet); err != nil {
		return err
	}
	if !strings.EqualFold(hosts.Digest(packet), digest) {
		return errors.New("请求内容已变化")
	}
	if err = json.Unmarshal(packet, &change); err != nil {
		return err
	}
	var message string
	if err = hosts.WriteSystem(change); err != nil {
		message = err.Error()
	}
	return json.NewEncoder(conn).Encode(message)
}
