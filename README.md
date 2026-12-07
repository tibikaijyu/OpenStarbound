# OpenStarbound

[English](README.en.md)

Starbound 1.4.4 をベースに開発された OpenStarbound のフォークです。日本語IMEでの入力に対応し、ゲームの描画、ワールド保存、マルチプレイの処理を見直しています。プレイには、所有している Starbound のゲームデータが必要です。[上流リポジトリ](https://github.com/OpenStarbound/OpenStarbound)

## 上流のOpenStarboundからの主な変更

比較元は、フォークの変更を加える直前の上流コミット `bf99d5b` です。[コミット差分](https://github.com/tibikaijyu/OpenStarbound/compare/bf99d5bfa6d6403a2f81b20161a7da1ce7324087...main)

- **日本語IME**　チャット、キャラクター名、検索などの標準入力欄に変換中の文字列を表示します。チャットでは変換の確定と送信を分け、結合濁点を含む文字も一文字ずつ移動・削除できます。[日本語入力ガイド](doc/japanese-input.md)
- **高FPS描画**　ゲームの固定更新と描画を分け、シミュレーションの更新頻度を保ちながら、描画上限を最大240 FPSに設定できます。
- **CPU並列処理と画面設定**　地形・液体の描画準備や一部の経路探索を共有CPUワーカーで処理できます。ゲーム内の **Options → Graphics** でワーカー数とUIの表示倍率を変更できます。
- **ワールド保存**　定期保存に向けてタイルデータを事前に圧縮できるようにしました。新しい保存が確定するまで、直前に確定したワールドデータを保持します。
- **マルチプレイ**　接続ごとの送受信処理量の制限、同じワールドを配信する際の準備処理の共有、ワープ先のバックグラウンド読み込みを有効にできるようにしました。
- **性能計測とビルド**　CPU・GPU・通信・保存の計測と再現用の手順を追加しました。クエストの状態検索やLuaとJSONの変換も見直し、ClangのPGOとThinLTOをビルド時に選べるようにしました。

描画上限、共有CPUワーカー、通信と保存の追加設定、および計測結果は [性能設定と検証手順](doc/performance/README.md) を参照してください。

## ダウンロードと導入

1. [このフォークのリリース](https://github.com/tibikaijyu/OpenStarbound/releases) から、OSとCPUに合った配布ファイルを選びます。WindowsではインストーラーとクライアントZIPを選べます。専用サーバーを立てる場合は、WindowsとLinuxではサーバー用の配布ファイルを使います。macOS版には専用サーバーも入っています。
2. インストールまたは展開したら、所有している Starbound の `assets/packed.pak` を OpenStarbound の `assets/` にコピーします。標準の楽器曲も使う場合は、元の `assets/user/` をコピーします。
3. OpenStarbound を起動します。セーブや設定を引き継ぐ場合は `storage/` を、手動で導入したMODを引き継ぐ場合は `mods/` をコピーできます。Steamを起動した状態で OpenStarbound を起動すると、購読済みの Steam Workshop MODが読み込まれます。

上流版の配布先は [OpenStarbound公式リリース](https://github.com/OpenStarbound/OpenStarbound/releases/latest) です。

## MOD開発とソースからのビルド

上流の主な機能には、LuaによるJSON・画像パッチ、複数フォント、追加コマンド、位置情報付きボイスチャットがあります。Lua APIは [OpenStarboundのLuaリファレンス](doc/lua/openstarbound/) を参照してください。リポジトリ内のビルド設定は [CMakeプリセット](source/CMakePresets.json) にあります。OS別の依存関係とビルド手順は [英語版のビルドガイド](README.en.md#building) に掲載しています。
