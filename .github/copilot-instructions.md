# GitHub Copilot 專案說明

修改這個專案前，請先閱讀並遵守根目錄的 [AGENTS.md](../AGENTS.md)。

最重要的幾點：

- 編譯到 `build/test`（`make BUILD=build/test`，Windows 用 `gmake CROSS= BUILD=build/test`），不能有警告。
- 格式字串的寬字串一律用 `%ls`。
- `mcp` 模式的 stdout 只能有 MCP 訊息。
- 回覆、註解、訊息和文件使用繁體中文，commit 訊息使用英文。
