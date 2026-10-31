# HoverSize

エクスプローラーでフォルダーにカーソルを合わせると、配下の合計サイズ・ファイル数・フォルダー数をツールチップで表示する Windows 常駐ユーティリティです。

詳細な仕様は [docs/SPECIFICATION.md](docs/SPECIFICATION.md) を参照してください。

## 動作環境

* Windows 10 1709 以降 / Windows 11 (x64)
* 管理者権限は不要です

## ビルド

Visual Studio 2022 / 2026 (C++ によるデスクトップ開発) と CMake 3.25+、Ninja が必要です。
「x64 Native Tools Command Prompt」から次を実行します。

```bat
cmake -G Ninja -B build-clangd -DCMAKE_BUILD_TYPE=Release
cmake --build build-clangd
```

`build-clangd\HoverSize.exe` を起動すると、タスクトレイに常駐します。終了はトレイアイコンの右クリックメニューから行います。
