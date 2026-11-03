<div align="center">

<img src="docs/images/icon.png" width="96" alt="HoverSize">

# HoverSize

**フォルダーにカーソルを合わせるだけで、中身の合計サイズがわかる。**

エクスプローラーに「フォルダーのサイズ」を足す、軽量な Windows 常駐ツール

[![CI](https://github.com/SBTeruru/HoverSize/actions/workflows/ci.yml/badge.svg)](https://github.com/SBTeruru/HoverSize/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE) ![Windows 10 | 11](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D4?logo=windows&logoColor=white) ![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=cplusplus&logoColor=white)

</div>

---

```
┌────────────────────────────────────────────┐
│ Projects                                   │
│ サイズ: 4.70 GB (ディスク上 4.77 GB)          │
│ 子フォルダー: HoverSize, dotfiles, notes...  │
│ ファイル 1,234  /  フォルダー 56              │
└────────────────────────────────────────────┘
```

エクスプローラーはフォルダーのサイズを一覧に出してくれません。プロパティを開いて待つ代わりに、HoverSize はカーソルを止めたその場で配下を走査し、ツールチップに表示します。

## ✨ 特長

* **⚡ 速い**: ディレクトリを複数スレッドで並列に列挙し、10 万ファイルを約 14 ms で集計します。結果はキャッシュし、USN ジャーナルで変更を検知すると破棄します
* **🪶 軽い**: 待機中のメモリは約 4.5 MB。エクスプローラーにコードを注入せず、外から項目を読み取るだけです
* **🧭 どこでも**: エクスプローラーのファイル一覧・ナビゲーションペイン・タブ、デスクトップ、ファイルを開く / 保存ダイアログに対応します
* **📄 ファイルにも**: ファイルではサイズ・更新日時・種類をすぐに表示します (中身は読まないので、OneDrive のオンライン専用ファイルもダウンロードされません)
* **📈 最後まで数える**: 巨大なフォルダーでも打ち切らず、走査中の値を `…` 付きで経過秒数とともに数え上げ、終わった瞬間に確定値を表示・キャッシュします
* **🥧 割合もわかる**: 親フォルダーやドライブの使用量に占める割合 (%) を表示し、ドライブではすぐに使用量を出します。追加の走査はしません
* **🛡️ 邪魔をしない**: 走査は低い優先度で動き、カーソルを外せばすぐ止まります。応答しないネットワークドライブでも止まりません
* **🎨 なじむ**: ライト / ダークモードとモニターごとの DPI に追従します。管理者権限は不要です

## 📊 パフォーマンス

NVMe SSD・ファイルシステムキャッシュがウォームな状態での実測値です ([詳細](docs/SPECIFICATION.md#5-非機能要件--ベンチマーク-kpi))。

| 計測項目 | 結果 |
| :--- | ---: |
| 10 万ファイル / 1,100 フォルダーの走査 | **13.8 ms** |
| `C:\Program Files` (43 万ファイル / 7.1 万フォルダー) の走査 | **646 ms** |
| キャッシュ済みの結果の検索 | **18 ns** |
| ツールチップの描画 | **0.8〜2.1 ms** |
| 待機中のメモリ (プライベートバイト) | **4.4〜4.7 MB** |

## 🚀 はじめかた

### 動作環境

* Windows 10 1709 以降 / Windows 11 (x64)

### 入手

[Releases](https://github.com/SBTeruru/HoverSize/releases/latest) から `HoverSize-<バージョン>-x64.zip` をダウンロードして、好きな場所に展開します。インストールは不要で、Visual C++ ランタイムなどを別に入れる必要もありません。ARM 版の Windows 11 でも、x64 版がそのまま動きます。

> [!NOTE]
> HoverSize の exe にはコード署名をしていないので、初めて起動するときに「Windows によって PC が保護されました」と表示されることがあります。「詳細情報」→「実行」で起動できます。ダウンロードしたファイルが壊れていないかは、同じリリースの `SHA256SUMS.txt` と見比べて確かめられます。

開発中の最新版は、[GitHub Actions](https://github.com/SBTeruru/HoverSize/actions/workflows/ci.yml) の実行結果の成果物 (Artifacts) からも入手できます (GitHub へのサインインが必要です)。

ソースからビルドする場合は、Visual Studio 2022 / 2026 (C++ によるデスクトップ開発)・CMake 3.25+・Ninja を用意し、「x64 Native Tools Command Prompt」から次を実行します。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

`HoverSize.exe` を起動すると、タスクトレイに常駐します。

### 管理者として実行する (任意)

普段は管理者権限なしで動き、アクセス制限のあるフォルダー (システム領域など) は「一部の項目にアクセスできませんでした」と表示して、読めた分だけを概算 (`+` 付き) で数えます。`HoverSize.exe` を右クリックして「管理者として実行」すると、Administrators に読み取りが許可されたフォルダーも数えられるので、`C:\Program Files` などのサイズを最後まで正確に出せます。

* HoverSize は特権を使いません。管理者として実行したときも、Windows のアクセス権の範囲で読むだけです。
* 「設定ファイルを開く」で開くアプリ (`.json` に関連付けたエディターなど) も管理者権限で起動します。
* 「Windows 起動時に実行」による自動実行では、管理者として起動されません。

## 🖱️ 使い方

フォルダーやファイルにカーソルを合わせて止めるだけです。

* `C:\Program Files` のようなドライブ直下のフォルダーでは「ドライブ使用量の 1.8%」のように、ドライブの使用量に占める割合を表示します。
* それより深いフォルダーでは「親フォルダーの 16.9%」を表示します。親フォルダーは走査しないので、先に親フォルダーにホバーして数え終えておくと表示されます。
* シンボリックリンクやジャンクションでは、リンク先を数えてタイトルに「(リンク先)」と付けます。

トレイアイコンの右クリックメニューから次の操作ができます。

| メニュー | 内容 |
| :--- | :--- |
| HoverSize について | バージョンと設定ファイルの場所を表示します |
| キャッシュをクリア | 覚えている走査結果をすべて消し、次のホバーから数え直します |
| 設定ファイルを開く | `config.json` を開きます。保存するとすぐに反映されます (`renderer` だけは次の起動から) |
| Windows 起動時に実行 | 自動実行の登録 / 解除 (HKCU の Run キー。管理者権限は不要) |
| 一時停止 / 再開 | 一時停止中は何も表示しません |
| 終了 | |

## ⚙️ 設定

実行ファイルと同じフォルダーに `config.json` を置くとそれを使います (ポータブル運用)。無ければ `%APPDATA%\HoverSize\config.json` を使い、初回起動時に既定値で作ります。

```json
{
  "debounce_ms": 200,
  "scan_timeout_ms": 0,
  "enable_network_drives": true,
  "cache_ttl_watched_sec": 600,
  "cache_ttl_unwatched_sec": 60,
  "renderer": "dcomp"
}
```

| キー | 内容 |
| :--- | :--- |
| `debounce_ms` | カーソルがこの時間止まったら表示する (0〜5000) |
| `scan_timeout_ms` | フォルダーの走査をこの時間で打ち切り、概算 (`+` 付き) を表示する。0 (既定) なら打ち切らずに最後まで走査する (0〜600000) |
| `enable_network_drives` | `false` ならネットワークドライブ上のフォルダーを走査しない |
| `cache_ttl_watched_sec` | 変更を追跡しているドライブ (NTFS など) の結果を覚えておく秒数 |
| `cache_ttl_unwatched_sec` | 変更を追跡できないドライブ (FAT・ネットワークなど) の結果を覚えておく秒数 |
| `renderer` | `"dcomp"` (DirectComposition、使えなければ GDI) / `"gdi"` |

範囲外の値や型の違う値は既定値になります。`//` コメントも書けます。

> [!NOTE]
> **v1.0 から更新した場合**: v1.0 が作った `config.json` には `"scan_timeout_ms": 500` が書かれていて、更新後もそのまま使われます (既定値が変わるのは、キーが無いときだけです)。v1.1.0 以降の「最後まで数える」動作にするには、`0` に書き換えてください。保存するとすぐに反映されます。打ち切った概算 (`+` 付き) はキャッシュに残るので、すぐに確かめたいときはトレイメニューの「キャッシュをクリア」を選んでください。

起動引数 `--renderer=dcomp` / `--renderer=gdi` で、描画方式を `config.json` より優先して指定することもできます。

## 📚 ドキュメント

* [仕様書 (docs/SPECIFICATION.md)](docs/SPECIFICATION.md): 動作の詳細・設計・ベンチマーク
* [開発ガイド (docs/DEVELOPMENT.md)](docs/DEVELOPMENT.md): テスト・ベンチマーク・ASan・プロファイリング・CI

## 📝 ライセンス

[MIT License](LICENSE) © 2026 SBTeruru
