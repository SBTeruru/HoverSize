# HoverSize

エクスプローラーでフォルダーにカーソルを合わせると、配下の合計サイズ (ディスク上のサイズ)・子フォルダー名・ファイル数・フォルダー数をツールチップで表示する Windows 常駐ユーティリティです。ファイルにカーソルを合わせた場合は、サイズ・更新日時・種類を表示します。

詳細な仕様は [docs/SPECIFICATION.md](docs/SPECIFICATION.md) を参照してください。

## 動作環境

* Windows 10 1709 以降 / Windows 11 (x64)
* 管理者権限は不要です

## ビルド

Visual Studio 2022 / 2026 (C++ によるデスクトップ開発) と CMake 3.25+、Ninja が必要です。
「x64 Native Tools Command Prompt」から次を実行します。初回は外部ライブラリを GitHub から取得します。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

`build-release\HoverSize.exe` を起動すると、タスクトレイに常駐します。終了はトレイアイコンの右クリックメニューから行います。

### 起動引数

| 引数 | 内容 |
| :--- | :--- |
| `--renderer=dcomp` | DirectComposition + Direct2D で描画する (既定。初期化に失敗したら GDI) |
| `--renderer=gdi` | GDI で描画する |

## テストとベンチマーク

CMake のオプションで有効にします (既定はどちらも OFF)。

```bat
cmake -G Ninja -B build-release -DCMAKE_BUILD_TYPE=Release -DHOVERSIZE_BUILD_TESTS=ON -DHOVERSIZE_BUILD_BENCHMARKS=ON
cmake --build build-release

rem 単体テスト (Catch2)
build-release\tests\hoversize_tests.exe

rem ベンチマーク (Google Benchmark)。初回は %TEMP%\HoverSizeBench に 10 万ファイルのテスト用ツリーを作ります
build-release\bench\hoversize_bench.exe

rem 任意のフォルダーの走査も計測する
set HOVERSIZE_BENCH_DIR=C:\Program Files
build-release\bench\hoversize_bench.exe --benchmark_filter=EnvDir
```

`ctest --test-dir build-release` でもテストを実行できます。
