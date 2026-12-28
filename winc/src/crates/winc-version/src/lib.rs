//! 产品版本号。
//!
//! 版本号写在仓库根目录的 `VERSION` 文件里，编译时嵌入；发布脚本读的是同一个文件
//! （`release/common/version.mjs`）。各 crate 的包版本（`CARGO_PKG_VERSION`）不随发布变化：
//! 包版本参与编译产物的散列，一变所有 crate 都要从头重新编译，旧产物留在 `target` 里。

/// 产品版本号，例如 `0.1.592`。
pub const VERSION: &str = include_str!("../../../VERSION").trim_ascii();

/// Win8.1 版在同一个上游版本上的第几次发布；每发一次新的 Win8.1 版加一。
pub const WIN81_BUILD: u32 = 1;

/// Win8.1 版的完整版本号：`{上游版本}-win81.{WIN81_BUILD}`，例如 `0.3.1030-win81.1`。
/// 更新检查拿它和 appcast 里的版本比较，「关于」页也显示它。
pub fn current_version() -> &'static str {
    static CURRENT: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    CURRENT.get_or_init(|| format!("{VERSION}-win81.{WIN81_BUILD}"))
}
