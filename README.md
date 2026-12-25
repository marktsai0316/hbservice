# hbservice with MCP 

用 C 寫的 Windows Service：每秒產生一次 heartbeat，記錄 CPU、記憶體、iGPU、dGPU、NPU 使用率，
並在本機登入者的桌面發出 beep 聲。螢幕右上角會持續顯示使用率；
解除鎖定螢幕時，左上角會顯示「Unlocked Screen」3 秒。
在 Linux 上編譯，在 64 位元 Windows 10 / Server 2016 以上執行。

## 編譯（Ubuntu / Debian）

```bash
sudo apt install make gcc-mingw-w64-x86-64
make
```

產出 `build/hbservice.exe` 和 `build/hbservice.ini`，不需要其他 DLL；
另外會產生 SBOM `build/hbservice.cdx.json`。

在 Windows 上用 MinGW-w64 編譯（需要 `sh`、`sed` 等工具，例如在 Git Bash 執行）：

```bash
gmake CROSS=
```

服務執行中會鎖住 exe。要更新 `build` 裡正在使用的程式，請先 `stop`，編譯後再 `start`。
`make clean` 會保留 `build/hbservice.ini`。

## 安裝

把兩個檔案放到 `C:\Program Files\hbservice\`，然後執行：

```powershell
.\hbservice.exe install
.\hbservice.exe start
```

| 指令 | 功能 | 需要管理員 |
|---|---|---|
| `install` | 安裝服務，開機自動啟動，異常結束後自動重啟 | 是 |
| `uninstall` | 停止並移除服務 | 是 |
| `start` / `stop` / `restart` | 控制服務，等狀態確實改變才結束 | 是 |
| `status` | 顯示版本、狀態、PID、beep 與 osd 開關、最後一次 heartbeat | 否 |
| `heartbeat` | 顯示服務最後記錄的 heartbeat 與使用率（`heartbeat.txt`） | 否 |
| `usage` | 當場取樣 1 秒，顯示目前的 CPU、記憶體、iGPU、dGPU、NPU 使用率 | 否 |
| `beep [on\|off]` | 開啟或關閉 beep，立即生效；省略則顯示目前設定 | 設定檔不可寫入時才需要 |
| `osd [on\|off]` | 開啟或關閉右上角的[使用率 OSD](#使用率-osd)，立即生效；省略則顯示目前設定 | 設定檔不可寫入時才需要 |
| `version` | 顯示版本 | 否 |
| `log [筆數]` | 顯示最近的 log，預設 20 筆 | 否 |
| `sbom [json]` | 顯示程式包含的元件；`json` 輸出完整 SBOM | 否 |
| `console [秒數]` | 不安裝服務，直接在命令列執行，用於[除錯和試用](#console-模式) | 否 |
| `mcp` | MCP server，由 [AI 工具](#mcp-server)啟動，不能手動操作 | 否 |

需要管理員的指令會自動顯示 UAC 視窗。腳本中請加 `--no-elevate`，權限不足時直接傳回代碼 5。

結束代碼：0 成功、1 失敗、2 用法錯誤、3 服務未執行、5 權限不足。

`status` 的輸出範例：

```
版本：1.5.0
狀態：執行中
PID：1234
beep：開啟
osd：開啟
最後一次 heartbeat：2026-12-24 11:46:50（0 秒前，第 199 次）
```

版本是所執行的 exe 的版本；服務本身的版本會在啟動時寫入 log。

## console 模式

不安裝服務，直接在命令列執行 heartbeat、beep 和使用率，結果即時顯示在畫面上：

```powershell
.\hbservice.exe console      # 按 Ctrl+C 結束
.\hbservice.exe console 10   # 執行 10 秒
```

適合在修改程式或設定後先確認結果，或在別台電腦試跑（例如確認有沒有抓到 dGPU、NPU）。

| | `console` | 服務 |
|---|---|---|
| 管理員權限 | 不需要 | 安裝、啟動、停止時需要 |
| 執行期間 | 按 Ctrl+C 或關閉視窗就結束 | 在背景執行，開機自動啟動 |
| 輸出 | 畫面 | `hbservice.log` 和 `heartbeat.txt` |
| 發聲 | 自己發聲 | 在登入者的 session 啟動發聲程式 |
| 登入、鎖定、睡眠等事件 | 不記錄 | 記錄 |
| 使用率 OSD、解除鎖定的提示 | 不顯示 | 顯示 |

兩者使用同一份 `hbservice.ini`。同時執行時會各自發聲。

## MCP server

`hbservice.exe mcp` 讓支援 [MCP](https://modelcontextprotocol.io/) 的 AI 工具查詢和操作 hbservice，不需要安裝其他程式。
在 AI 工具的 MCP 設定中加入（路徑換成 exe 實際的位置）：

```json
{
  "mcpServers": {
    "hbservice": {
      "command": "C:\\Program Files\\hbservice\\hbservice.exe",
      "args": ["mcp"]
    }
  }
}
```

Claude Code 可以用指令加入：

```powershell
claude mcp add hbservice -- "C:\Program Files\hbservice\hbservice.exe" mcp
```

| 工具 | 功能 | UAC |
|---|---|---|
| `status`、`heartbeat`、`usage` | 與同名指令相同 | 否 |
| `log` | 最近的 log，`lines` 為 1 到 1000，預設 20 | 否 |
| `set_beep`、`set_osd` | 以 `enabled` 開啟或關閉 | 設定檔不可寫入時才需要 |
| `start`、`stop`、`restart` | 控制服務，並附上執行後的狀態 | 是 |

- 程式以 AI 工具的權限執行。需要管理員的動作每次都會顯示 UAC 視窗，由使用者確認。
  如果 AI 工具本身以管理員身分執行，就不會再詢問。
- 不提供 `install` 和 `uninstall`，請自行在命令列執行。
- log 含有登入、鎖定螢幕等時間，查詢結果會交給 AI 工具，並可能傳送到它的服務供應商。
- 只支援 stdio，不會開啟網路連線。支援的 MCP 版本：2026-07-28、2025-11-25、2025-06-18、2024-11-05。
- 要求依序處理。等待 UAC 時，後面的要求要等它結束；超過 200 秒會回報逾時。
- AI 工具連線期間會鎖住 exe。更新程式前，除了停止服務，也要先中斷 MCP 連線。

### 用 Claude Desktop 測試

先確認 server 本身正常。以下指令應輸出一行 JSON，內含使用率和 `"isError":false`，不需要安裝服務：

```powershell
[Console]::OutputEncoding = [Text.Encoding]::UTF8
'{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"usage"}}' | .\hbservice.exe mcp
```

再依使用的位置加入設定，內容同上面的 JSON。一般聊天和 Code 分頁的設定是分開的：

| 位置 | 設定檔 | 套用方式 |
|---|---|---|
| 一般聊天 | 「設定 → 開發者 → 編輯設定」開啟的 `claude_desktop_config.json`；已有內容時，只合併 `mcpServers` 這一段 | 從系統匣完全結束 Claude Desktop，再重新開啟 |
| Code 分頁 | 專案資料夾的 `.mcp.json` | 開新的 session，並同意使用這個 server |

最後在對話中依序測試。啟動和停止需要先[安裝服務](#安裝)：

| 輸入 | UAC | 預期結果 |
|---|---|---|
| 用 hbservice 查目前的 CPU 使用率 | 不會出現 | 顯示使用率 |
| 用 hbservice 顯示最近 5 筆 log | 不會出現 | 顯示 5 筆紀錄 |
| 用 hbservice 啟動服務 | 按「是」 | 狀態為執行中，並聽到 beep |
| 用 hbservice 停止服務 | 按「否」 | 回報已取消、沒有自動重試，服務仍在執行 |
| 用 hbservice 停止服務 | 按「是」 | 狀態為已停止 |

請確認 Claude 呼叫的是 hbservice 的 MCP 工具，而不是自己在命令列執行 `hbservice.exe`。
如果看不到工具，請檢查 JSON 中的路徑是否正確，並使用雙反斜線 `\\`。

所有工具的測試步驟與實測結果請見 [MCP 測試紀錄](docs/mcp-test.md)。

### 在 ChatGPT 桌面版使用

ChatGPT 桌面版與 Codex CLI、IDE 擴充功能共用設定檔 `%USERPROFILE%\.codex\config.toml`，格式是 TOML，不是上面的 JSON。

1. 開啟設定檔：

   ```powershell
   notepad "$env:USERPROFILE\.codex\config.toml"
   ```

2. 在檔案最後加入下方的內容，保留原有設定（路徑換成 exe 實際的位置）。
3. 從系統匣完全結束 ChatGPT，再重新開啟。
4. 開一個本機的 Codex 對話，輸入 `/mcp`，確認清單中有 `hbservice`。
5. 輸入「用 hbservice 查目前的 CPU 使用率」，應顯示使用率。不會出現 UAC，也不需要安裝服務。

```toml
[mcp_servers.hbservice]
command = 'C:\Program Files\hbservice\hbservice.exe'
args = ["mcp"]
tool_timeout_sec = 210
```

- 路徑要用單引號。雙引號中的反斜線會被當成跳脫字元，造成設定檔無法讀取。
- `tool_timeout_sec` 預設為 60 秒，比等待 UAC 的上限 200 秒短，所以要調高。
- 也可以從「Settings → MCP servers → Add server」加入，類型選 STDIO。
- 網頁版和手機版 ChatGPT 不會讀取這份設定，只能連接有公開 HTTPS 網址的 MCP server，請見[遠端使用](#遠端使用)。

詳細設定請見 [OpenAI 的 MCP 文件](https://developers.openai.com/codex/mcp)。

### 遠端使用

hbservice 沒有網路端點，不能直接從其他裝置連線。請依情境選擇：

| 情境 | 做法 |
|---|---|
| 從手機或其他電腦操作這台電腦上的 Claude Code | Remote Control（建議） |
| 其他電腦上的 AI 工具要使用 | 透過 SSH 執行 |
| claude.ai 的一般聊天，或 ChatGPT 網頁版、手機版要使用 | 目前不支援。自訂 connector 需要公開的 HTTPS 網址，必須另外架設轉接程式和身分驗證 |

**Remote Control**：在已設定 hbservice 的專案資料夾執行以下指令，再從 claude.ai/code 或手機 App 連線。電腦要保持開機，指令也要持續執行。

```powershell
claude remote-control
```

UAC 視窗會顯示在這台電腦的螢幕上，不在電腦前就無法確認 `start`、`stop`、`restart`。查詢類的工具不受影響。

**SSH**：這台電腦要先啟用 OpenSSH Server，並設定金鑰登入。然後在另一台電腦執行（換成實際的帳號、主機和路徑）：

```powershell
claude mcp add hbservice -- ssh user@host "C:\hbservice\hbservice.exe" mcp
```

- exe 請放在不含空格的路徑，否則遠端會把路徑拆開。
- 建議使用一般使用者帳號，並且只做查詢。以系統管理員帳號登入時，SSH 通常已有完整的管理員權限，
  `start`、`stop`、`restart` 可能不會再顯示 UAC 視窗，而是直接執行。

不要把 hbservice 轉接到沒有身分驗證的公開網址，否則知道網址的人都能讀取 log，也能呼叫控制服務的工具。

## 設定

設定檔 `hbservice.ini` 與 exe 放在同一個資料夾。除了 `[beep]` 和 `[osd]` 的 `enabled` 會立即生效，
其他項目要 `restart` 才會套用。

| 區段 | 項目 | 預設 | 說明 |
|---|---|---|---|
| `[heartbeat]` | `interval_ms` | 1000 | 間隔，200 到 3600000 毫秒 |
| `[beep]` | `enabled` | 1 | 1 開啟、0 關閉，也可以用 `beep on` / `beep off` 切換 |
| `[beep]` | `frequency_hz` | 800 | 頻率，37 到 32767 Hz |
| `[beep]` | `duration_ms` | 100 | 長度，10 到 5000 毫秒，最長為間隔的一半 |
| `[usage]` | `enabled` | 1 | 是否取得使用率 |
| `[osd]` | `enabled` | 1 | 是否顯示使用率 OSD，也可以用 `osd on` / `osd off` 切換 |

## 運作方式

- 服務在 Session 0 以 LocalSystem 執行，那裡的 `Beep()` 使用者聽不到。
  所以服務會用登入者的權限，在其 session 啟動同一個程式的 `beeper` 模式。
- 服務每次 heartbeat 會觸發一個 event，`beeper` 收到才發聲。服務停止或卡住，聲音就會停。
- 聲音用 waveOut 播放，兩聲之間持續播放靜音，間隔才會準確。Windows 的 `Beep()` 實測會
  延遲約 0.6 秒，且聲音不完整。持續播放可能會讓電腦不會自動進入睡眠。
- 沒有人在本機登入時沒有聲音，heartbeat 照常執行。不支援遠端桌面的 session。
- 解除鎖定時，服務同樣以登入者的權限啟動 `osd-unlock` 模式，在主螢幕左上角顯示提示，3 秒後自動結束。
  提示不會搶走焦點，滑鼠點擊也會穿透；全螢幕獨佔的程式（例如部分遊戲）可能會蓋住它。
  執行 `hbservice.exe osd-unlock` 可以預覽。
- 已知問題：剛開始發聲時音訊裝置需要時間啟動，前兩聲可能靠得很近，之後恢復正常。

## 使用率

- 來源是 Windows 效能計數器，算法比照工作管理員：GPU / NPU 取最忙的引擎。
- iGPU、dGPU、NPU 由 DXGI 與 DXCore 的硬體屬性區分。GPU / NPU 需要 Windows 10 2004 以上，
  NPU 還需要驅動程式與 Windows 版本提供計數器。較舊的系統只有 CPU 和記憶體。
- 記憶體（RAM）的已使用量是總量減去可用量，和工作管理員相同；總量是 Windows 可以使用的實體記憶體。
- dGPU 和 NPU 尚未在實際硬體上驗證。
- 每秒在獨立執行緒取樣一次，數值是前 1 秒的平均，每次 heartbeat 寫入 `heartbeat.txt`：

```
cpu_percent=12.3
cpu_name=Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz
ram_percent=50.0
ram_used_mb=8150
ram_total_mb=16300
igpu0_percent=4.5
igpu0_name=Intel(R) UHD Graphics 630
```

同類裝置有多個時依序編號（`dgpu0`、`dgpu1`）。值留空代表沒有資料；沒有該裝置就沒有該行。

`heartbeat.txt` 只保留最後一次的數值，可以用 `heartbeat` 指令查看：

```
時間：2026-12-24 11:46:50（0 秒前，第 199 次）
PID：1234
  CPU    12.3%  Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz
  RAM    50.0%  8.0 / 15.9 GB
  iGPU    4.5%  Intel(R) UHD Graphics 630
  dGPU  未偵測到
  NPU   未偵測到
```

服務停止後，這裡會停在最後一次的數值。要看現在的使用率請用 `usage`，它不需要服務執行。

## 使用率 OSD

服務執行時，本機登入者的主螢幕右上角會顯示 CPU、記憶體、iGPU、dGPU、NPU 的使用率，每次 heartbeat 更新。

- 半透明的深色底板，隱約看得到後面的畫面；文字和長條不透明，在淺色或深色畫面上都看得清楚。
- 保持在最上層，不會搶走焦點，滑鼠點擊會穿透到後面的視窗。全螢幕獨佔的程式可能會蓋住它。
- 長條低於 60% 為綠色，60% 以上為橘色，85% 以上為紅色。沒有資料時顯示「–」，沒有該裝置就不顯示。
- 數值來自 `heartbeat.txt`，所以 `[usage]` 的 `enabled` 設為 0 時不會顯示。
- 服務停止或卡住時會自動消失。
- 不想顯示時執行 `hbservice.exe osd off`，不需要重新啟動服務。

## 版本與 SBOM

- 版本只寫在 `VERSION`（`x.y.z`），編譯時會帶入程式、Windows 檔案內容和 SBOM。
  發行時請建立對應的 git tag，例如 `v1.1.0`。
- SBOM（軟體物料清單）列出程式包含和使用的元件與版本，可以用來查詢授權或已知漏洞。
  格式為 CycloneDX 1.6 JSON，由 `tools/sbom.sh` 在每次編譯後產生，內容包括 exe 的
  SHA-256、靜態連結的函式庫（MinGW-w64、libgcc），以及使用到的 Windows 系統 DLL。
- 設定 `SOURCE_DATE_EPOCH` 可以固定 SBOM 的時間。

### 查詢 SBOM

SBOM 內嵌在 exe 裡，只有 exe 也能查詢：

```powershell
# 元件清單
.\hbservice.exe sbom

# 匯出 CycloneDX JSON，供其他工具使用
.\hbservice.exe sbom json | Out-File sbom.json -Encoding ascii
```

不要用 `>` 匯出：Windows PowerShell 5.1 會存成 UTF-16，有些工具無法讀取。

元件清單範例（版本依編譯器而不同）：

```
hbservice 1.1.0

編進程式的第三方元件：
  mingw-w64-runtime 6.0.0
  libgcc 8.3.0

使用的 Windows 內建 DLL：
  advapi32.dll
  ...
```

- **編進程式的第三方元件**：程式碼已包含在 exe 裡，有漏洞時要重新編譯才能更新。
- **Windows 內建 DLL**：不隨程式散布，由 Windows Update 更新，所以沒有列出版本。

SBOM 有兩份，內容只差在 exe 的雜湊值：

| | 內嵌（`sbom json`） | `build/hbservice.cdx.json` |
|---|---|---|
| 取得方式 | 只要有 exe | 編譯時產生，發布時要和 exe 一起提供 |
| exe 的 SHA-256 | 沒有，檔案無法包含自己的雜湊值 | 有，可以核對 exe 是否被更動 |

以下在專案資料夾用 PowerShell 查詢 `build/hbservice.cdx.json`：

```powershell
# 讀取 SBOM（以下指令都會用到 $sbom）
$sbom = Get-Content .\build\hbservice.cdx.json -Raw -Encoding utf8 | ConvertFrom-Json

# 列出所有元件：static 是編進 exe 的第三方程式碼，其餘是 Windows 內建 DLL
$sbom.components | Select-Object name, version, @{n='linkage'; e={$_.properties[0].value}}

# 只看編進 exe 的元件
$sbom.components | Where-Object { $_.properties[0].value -eq 'static' } | Select-Object name, version

# 確認 SBOM 與 exe 是同一次編譯的結果，應顯示 True
$sbom.metadata.component.hashes[0].content -eq (Get-FileHash .\build\hbservice.exe).Hash
```

Linux 可以用 `jq`：

```bash
jq -r '.components[] | [.name, .version // "-", .properties[0].value] | @tsv' build/hbservice.cdx.json
```

## 查詢 log

log 在 `C:\ProgramData\hbservice\hbservice.log`（UTF-8），一般使用者也能讀取。

```powershell
.\hbservice.exe log       # 最近 20 筆
.\hbservice.exe log 100   # 最近 100 筆
```

```
2026-12-24 12:01:42 服務啟動，版本 1.1.0，PID 521568，間隔 1000 ms
2026-12-24 12:01:43 已在 session 1 啟動發聲程式
2026-12-24 12:02:09 收到停止要求
2026-12-24 12:02:09 服務停止，共 26 次 heartbeat，結束代碼 0
```

每行是本地時間加上事件。`log` 會連同輪替過的舊檔一起顯示；還沒有任何紀錄時傳回代碼 1。
服務停止的結束代碼 0 代表正常，其他數字是 Windows 錯誤碼，可以用 `net helpmsg <代碼>` 查詢。

要即時觀看或搜尋時，直接用 PowerShell 讀取檔案：

```powershell
# 持續顯示新的紀錄，按 Ctrl+C 結束
Get-Content $env:ProgramData\hbservice\hbservice.log -Encoding utf8 -Tail 5 -Wait

# 搜尋特定事件
Select-String -Path $env:ProgramData\hbservice\hbservice.log -Encoding utf8 -Pattern '鎖定|登入|登出'

# 某一天的紀錄
Select-String -Path $env:ProgramData\hbservice\hbservice.log -Encoding utf8 -Pattern '^2026-12-24'
```

| 類別 | log 中的文字 |
|---|---|
| 服務 | `服務已安裝`、`服務已移除`、`服務啟動`、`收到停止要求`、`服務停止` |
| beep | `beep 已開啟`、`beep 已關閉`、`已在 session N 啟動發聲程式` |
| OSD | `osd 已開啟`、`osd 已關閉`、`已在 session N 啟動使用率 OSD` |
| 使用者 | `使用者登入`、`使用者登出`、`鎖定螢幕`、`解除鎖定`、`切換到本機畫面`、`離開本機畫面` |
| 遠端桌面 | `遠端桌面連線`、`遠端桌面中斷` |
| 系統 | `系統進入睡眠`、`系統喚醒（類型）`、`系統關機` |
| 錯誤 | `無法…`、`部分使用率無法取得`、`設定 … 超出範圍`、`…已結束（登出或異常），稍後重試` |

- 喚醒的類型有 `S1 睡眠`、`S2 睡眠`、`S3 睡眠`、`S4 休眠` 和 `快速啟動`，取自 Windows 系統事件紀錄
  （Kernel-Power 事件 42）。進入睡眠時還無法確定類型，所以寫在喚醒那一行；讀不到時顯示 `無法判斷類型`。
- `快速啟動` 代表上次按了「關機」，但 Windows 只是讓系統核心休眠。
- `session N` 是 Windows 的登入工作階段編號。只記編號，不記使用者名稱。heartbeat 和使用率不寫入 log，請看 `heartbeat.txt`。
- 超過 1 MB 時，舊內容會移到 `hbservice.log.1`，只保留一份。
- `console` 模式的訊息只顯示在畫面上，不寫入這個檔案。
- `uninstall` 不會刪除 log。

## 檔案

- `%ProgramData%\hbservice\heartbeat.txt`：最後一次 heartbeat 的 Unix 時間、次數、PID 與使用率
- `%ProgramData%\hbservice\hbservice.log`：事件與錯誤，見[查詢 log](#查詢-log)
- `hbservice.ini`：見[設定](#設定)
