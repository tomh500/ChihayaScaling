#include "pch.h"
#include "ChihayaScaling.h"
#include "Strings.h"
#include <unordered_map>

namespace chihaya {
using Words = std::unordered_map<std::string_view,std::string_view>;
static const Words japanese = {
    {"crop","枠の切り抜き"},{"cropAuto","ウィンドウ枠を自動で切り抜く"},{"cropOnStart","開始時に自動で切り抜く"},
    {"startBehavior","開始時の動作"},{"general","一般"},{"plusAcceleration","高速化のための新アルゴリズム（試験機能）"},
    {"plusPreview","ChihayaScaling+ の機能をお試しいただけます。"},
    {"plusPreviewMore","本製品を気に入っていただけたら、ChihayaScaling+ などの有料製品もぜひご検討ください。"},
    {"focusStart","5 秒後に最前面のウィンドウを取得"},{"focusIn","対象に切り替えてください。{0} 秒後に取得します。"},
    {"focusMissing","対象が見つからないため開始を中止しました。"},{"focusButton","開始（5 秒）"},
    {"cropHud","切り抜きと HUD"},{"cropStart","切り抜く"},{"cropClear","元に戻す"},{"cropNone","切り抜きなし"},
    {"cropActive","切り抜き済み · 左 {:.1f}% · 上 {:.1f}% · 右 {:.1f}% · 下 {:.1f}%"},
    {"cropHint","枠や四隅をドラッグしてください。下の入力欄で各辺をピクセル単位で調整できます。"},
    {"cropDimensions","元 {} × {}  →  切り抜き後 {} × {}  （左 {} · 上 {} · 右 {} · 下 {} px）"},
    {"cropLeft","左 (px)"},{"cropTop","上 (px)"},{"cropRight","右 (px)"},{"cropBottom","下 (px)"},
    {"recapture","再取得"},{"cropReset","全体に戻す"},{"cropApply","切り抜きを適用"},{"cropWait","映像を取得中…"},
    {"cropError","映像を取得できませんでした"},{"cancel","キャンセル"},{"settings","設定"},{"appearance","表示設定"},
    {"language","言語"},{"terminology","外来語に原語を併記する"},{"system","システム設定"},{"about","ソフトウェア情報"},
    {"engineInfo","フレーム生成"},{"uiInfo","UI ライブラリ"},{"referenceVersion","比較対象のバージョン"},
    {"modelLabel","モデル"},{"modeLabel","モード"},{"motionLabel","動き推定解像度"},{"filterLabel","拡大方式"},
    {"fxStandard","標準"},{"fxPerformance","パフォーマンス"},{"fxBackend","バックエンド"},
    {"fxWide","広範囲の動き"},{"fxPixel","ドット絵"},
    {"fxHint","SDR のみ。FlyHigh の調整は無効です。"},{"fxAiHint","AI は DirectX 11 で 2 倍固定です。"},
    {"engine.frayxelLoad","Frayxel 実行時または描画エラー"},
    {"engine.frayxelModel","Frayxel AI モデルが見つからないか無効です"},
    {"engine.frayxelMode","Frayxel 非対応の設定またはデバイスです"},
    {"qualityLabel","画質"},{"captureLabel","キャプチャ"},{"renderLabel","レンダリング設定"},
    {"manage","プロファイル管理"},{"displayPage","表示と出力"},{"gpuPage","GPU と転送"},{"renderGpu","描画用 GPU"},
    {"transfer","GPU 間転送"},{"transferLimit","転送解像度"},{"present","表示方式"},{"blend","合成方式"},
    {"theme","テーマ"},{"light","ライト"},{"dark","ダーク"},{"experimental","試験機能"},
    {"license","ライセンス"},{"thirdParty","第三者ライセンス"},{"fullLicense","ライセンス全文を表示"},
    {"fluxTerms","無効なライセンス"},{"ack","OK"},
    {"reportError","レポートを読み込めません。"},
    {"gdiHint","GDI では一部のゲームが黒く映る場合があります。"},
    {"closeAction","閉じるとき"},{"askClose","毎回確認する"},{"closeTitle","ChihayaScaling を閉じますか？"},
    {"toTray","トレイに格納"},{"exitApp","終了"},{"rememberClose","選択を記憶する"},
    {"restoreWindow","ウィンドウを表示"},{"trayFailed","トレイに追加できませんでした。"},
    {"licenseError","LICENSE を開けません"},
    {"licenseSummary","© 2026 tomh500。ChihayaScaling の独自部分は Nina 1.0（Apache 2.0 に追加条項を付したもの）に従い、使用、変更、再配布できます。指定のライセンスでの再配布は禁止されます。商品性や特定目的への適合性を含め、いかなる保証もありません。第三者の部品とモデルには各権利者のライセンスが適用されます。"},
    {"closeLicenses","閉じる"},{"credits","謝辞 · FluxScale の kldhsh123 氏と貢献者の皆様"},
    {"notices","全表記は実行ファイルと同じ場所の NOTICE.txt にあります。"},{"weightsLicense","FlyHigh モデルの重み"},
    {"focusTarget","5 秒後に最前面のウィンドウを取得"},{"cancelIn","中止（{0} 秒）"},
    {"newProfile","新規作成"},{"captureCursor","カーソルを取得"},{"independentCursor","カーソルを別に描画"},
    {"curve","性能グラフ"},{"row","行 "},{"rowEnd",""},{"copyProfile","複製"},{"renameProfile","名前を変更"},
    {"removeProfile","削除"},{"confirmDelete","もう一度押して削除"},{"removed","削除しました"},
    {"share","関連付けを除いて書き出す"},{"useTarget","選択したウィンドウに関連付ける"},
    {"bindExe","実行ファイルに関連付ける"},{"unbind","関連付けを解除"},{"notBound","関連付けなし"},
    {"exists","この名前は使用中です"},{"profileName","有効な名前を入力してください"},{"badExe","EXE を選択してください"},
    {"nameLabel","名前"},{"profileFiles","共有とバックアップ"},{"staticHud","静止 HUD を検出"},
    {"anchorMode","HUD 固定"},{"anchorHold","保持"},{"anchorContours","輪郭"},
    {"Autotune","GPU カーネル自動調整"},{"Crosswind","Crosswind 動き補正"},{"Vernier","Vernier サブピクセル補正"},
    {"NativeHdr","FP16 HDR 補間"},{"Ladder","FG2 / FG2s 自動選択"},{"Warmup","段階的なウォームアップ"},
    {"SlicePair","フレームペアの分割"},{"EvenSource","入力間隔の平準化"},{"HalfFast","半リフレッシュ時に低遅延を優先"},
    {"AutoSpread","位相間隔の自動調整"},{"Arrival","到着時刻を使用"},{"warming","ウォームアップ中"},
    {"switchFailed","アルゴリズムを切り替えられなかったため、以前の設定に戻しました。"},
    {"engine.hdrDx12","HDR には DirectX が必要です"},
    {"hudPin","細部を保護"},{"fhBlend","FlyHigh 標準"},{"softBlend","滑らかに合成"},{"decisiveBlend","高信頼フレーム優先"},
    {"hud","HUD"},{"regionHint","HUD をドラッグして囲むと、その範囲は元の映像を保ちます。"},
    {"regionTitle","HUD 保護領域"},{"reference","参照画像を選択"},{"undo","元に戻す"},{"redo","やり直す"},
    {"clearRegions","すべて消去"},{"revertRegions","変更を破棄"},{"imageError","参照画像を読み込めません"},
    {"smart","GPU 負荷を自動調整"},{"window","ゲームウィンドウを選択"},{"refresh","更新"},{"profiles","ゲーム設定一覧"},
    {"save","保存"},{"reset","初期設定に戻す"},{"generation","フレーム生成"},{"mode","フレーム生成方式"},
    {"target","目標 FPS"},{"fast","高速モード（GPU 負荷を軽減）"},{"scaling","超解像"},{"outputSettings","出力設定"},
    {"qualityMode","超解像の画質"},{"srQuality","画質優先"},{"srBalanced","バランス"},{"srFast","速度優先"},
    {"srCustom","カスタム"},{"srOn","オン"},{"srHelp","ゲームの解像度を下げると拡大できます。"},
    {"srOff","無効時はバイリニア方式で拡大します。"},{"outputMode","出力モード"},{"preview","プレビュー"},
    {"fullscreen","全画面表示"},{"ratio","拡大率"},{"fit","画面に合わせる"},{"one","最大 1×"},{"half","最大 1.5×"},
    {"two","最大 2×"},{"integer","整数倍"},{"filter","拡大方式"},{"sharp","輪郭適応拡大＋鮮鋭化"},
    {"linear","バイリニア"},{"nearest","最近傍 · ドット絵"},{"lanczos","Lanczos 2"},
    {"fsr","AMD FSR 1 · 輪郭再構成＋鮮鋭化"},{"nis","NVIDIA NIS · 方向別拡大"},{"bicubic","バイキュービック"},
    {"fsr3Sr","AMD FSR 3.1.6 · 時間超解像"},{"fsr3Fg","AMD FSR 3.1.6 · 2 倍"},
#ifdef CHI_FSR3
    {"fsr3Hint","実験版 · 推定動きベクトルと平面深度 · DX12 SDR"},
#else
    {"fsr3Hint","このビルドでは FSR 3 は利用できません"},
#endif
    {"engine.fsrMode","FSR 3 には DX12 と SDR 出力が必要です"},
    {"engine.fsrMissing","AMD FSR 3.1.6 ランタイムを読み込めません"},
    {"engine.fsrFailed","AMD FSR 3 の初期化または実行に失敗しました"},
    {"sync","同期モード"},{"vsync","垂直同期"},{"nosync","低遅延 · ティアリング可"},{"vrr","VRR · ティアリング可"},
    {"start","開始"},{"stop","停止"},{"pause","一時停止"},{"resume","再開"},{"starting","GPU と映像取得を初期化中…"},
    {"paused","一時停止中 · ゲームに戻ると再開します"},{"saved","保存しました"},{"ready","準備完了 · {0} 件のウィンドウ"},
    {"idle","停止中"},{"engine.unsupported","ウィンドウの取得は利用できません"},{"engine.restore","対象を元のサイズに戻してください"},
    {"engine.adapter","対応する DXGI アダプターがありません"},{"engine.lost","描画デバイスが失われました"},
    {"engine.dx12","DX12 の初期化に失敗しました"},{"renderer","描画エンジン"},{"engine.timeout","映像取得がタイムアウトしました"},
    {"engine.resize","入力サイズが変更されました。再開してください。"},{"engine.active","すでに実行中です"},
    {"engine.closed","対象が閉じられました。一覧を更新してください。"},{"engine.gpuError","GPU の初期化または描画に失敗しました"},
    {"engine.inactive","実行中の処理はありません"},{"engine.model","FlyHigh モデルを読み込めませんでした"},
    {"engine.lsfgMissing","対応する Steam 版 Lossless Scaling が見つかりません。別のモデルを選択してください"},
    {"engine.lsfgInit","Lossless Scaling を開始できません。対象ウィンドウとキャプチャ方式を確認してください"},
    {"engine.lsMix","フレーム生成をオフにするか、LSFG を選択してください。"},
    {"lsScaleOff","拡大するには LS フィルターを選択してください。"},
    {"lsIdle","Lossless Scaling の GPU 活動が 3 秒間検出されていません。"},
    {"lsAdaptive","可変"},
    {"lsRetired","LSFG 1 は廃止されました。別のモデルを選択してください。"},
    {"lsTitle","Lossless Scaling を試しますか？"},
    {"lsGenuine","正規版の Lossless Scaling をインストール済みの場合、"},
    {"lsOffer","LS1 による拡大や LSFG 3.1 / 4.0 などを試せます（実験的機能）。"},
    {"lsLater","Steam のインストール情報を確認します。後から設定で変更できます。"},
    {"lsNo","いいえ"},{"lsYes","試す"},{"lsSetting","Lossless Scaling 連携"},
    {"lsReady","LS フィルターと LSFG モデルを選択できます。"},{"lsDisabled","オフ。Steam の情報を確認しません。"},
    {"lsChecking","Steam のインストール情報を確認中…"},{"lsSteamMissing","Steam が見つかりません。"},
    {"lsIndexMissing","Steam ライブラリを読み込めません。"},
    {"lsNotInstalled","Steam 版 Lossless Scaling のインストールが確認できません。"},
    {"lsNoUser","Steam にログインして再試行してください。"},
    {"lsWrongOwner","現在の Steam アカウントとインストール記録が一致しません。"},
    {"lsFilesMissing","Steam で Lossless Scaling のファイルの整合性を確認してください。"},
    {"lsCaptureUnavailable","Windows ビルド 19041 以降が必要です。互換モードを確認してください。"},
    {"lsUnsupported","Lossless.dll のバージョンまたはハッシュが一致しません。"},
    {"lsLoadFailed","Lossless.dll または必要な関数を読み込めません。"},
    {"lsWorkerFailed","LSFG プロセスが異常終了しました。他のモデルは使用できます。"},
    {"lsTimedOut","LSFG プロセスがタイムアウトしました。"},
    {"engine.surface","表示出力が中断されました"},{"engine.noFrames","映像が届きません。ゲームの更新状態を確認してください。"},
    {"engine.noTearing","即時表示には対応していません。垂直同期を選択してください。"},
    {"engine.dxOutput","ゲーム画面に接続された GPU または WGC を選んでください。"},
    {"engine.dxBounds","回転していない 1 台の画面内にゲーム全体を収めてください。"},
    {"engine.hdrWgc","HDR には WGC が必要です。"},{"engine.captureInit","映像取得用デバイスの初期化に失敗しました"},
    {"engine.gpuInit","処理用 GPU の初期化に失敗しました"},{"badProfile","設定の形式、バージョンまたは値が無効です"},
    {"api","取得方式"},{"wgc","WGC · ウィンドウ"},{"desktop","DXGI · デスクトップ切り抜き"},
    {"desktopHelp","重なった画面も取得し、非アクティブ時は停止します。カーソルの表示はドライバーによります。"},
    {"strength","鮮鋭度 (%)"},{"frameModel","フレーム生成モデル"},{"classicModel","FlyHighFG · 標準"},
    {"fullModel","FlyHighFG2 · 完全版"},{"lightModel","FlyHighFG2s · 軽量版"},{"fixed2","固定 2×"},
    {"adaptive","可変 · 最大 4×"},{"fixed3","固定 3×"},{"fixed4","固定 4×"},{"pacer","FlyHigh Pacer · 低遅延"},
    {"quick","プリセット"},{"Competitive","対戦ゲーム"},{"Balanced","バランス"},{"Casual","カジュアル"},
    {"Video","動画"},{"sourceWindow","取得対象"},{"hint","対象を隠さず、解像度を変更したら再開してください。"},
    {"input","入力"},{"output","出力"},{"motionSize","動き推定解像度"},{"followFast","高速モードに合わせる"},
    {"motionAuto","自動選択"},{"height360","360p"},{"height480","480p"},{"height600","600p"},{"height800","800p"},
    {"motionNative","入力解像度"},{"resuming","再開中…"},{"previewTitle",PRODUCT_NAME " プレビュー"},
    {"default","既定"},{ "add","+ 現在のゲームを追加"},{"import","読み込む"},{"cursor","ゲームのカーソルを取得"},
    {"showFps","プレビューに FPS を表示"},{"manualPause","一時停止中"},{"gpu","フレーム生成・拡大用 GPU"},
    {"gpuCursor","GPU とカーソル"},{"auto","自動"},{"high","高性能"},{"low","省電力"},{"captureCard","取得用 GPU"},
    {"sourceCard","ゲーム画面の GPU"},{"renderCard","フレーム生成用 GPU"},{"transferMode","GPU 間転送（試験機能）"},
    {"compatTransfer","互換性優先"},{"directTransfer","性能優先 · D3D12"},{"transferSize","転送前に縮小（試験機能）"},
    {"nativeTransfer","元の解像度"},{"limit1440","最大 1440p"},{"limit1080","最大 1080p"},
    {"gpuFallback","GPU 異常時に代替方式を使用"},{"gpuRetried","今回のみ代替方式を使用しています"},
    {"engine.transfer","GPU 間転送に失敗しました"},{"font","文字サイズ"},{"color","文字色"},{"motionPasses","動き推定回数"},
    {"cursorScale","カーソル倍率 (%)"},{"osdFps","入力 / 出力 FPS"},{"osdCapture","取得遅延 / P95"},
    {"osdLow","下位 1% / GPU"},{"osdPresent","表示 / 倍率"},{"osdLoad","GPU 使用率"},{"osdMemory","ビデオメモリ"},
    {"osdLatency","処理遅延"},{"osdGenerated","生成 FPS"},{"osdRows","表示順序"},{"rowFps","処理 / 表示 FPS"},
    {"timeChart","間隔 / 遅延 ms"},{"loadChart","GPU / 生成率 %"},{"chartHint","開始すると直近 60 秒の推移を表示します"},
    {"chartRange","直近 60 秒 · 青は前者、橙は後者 · 範囲 0–{0} · {1} 件"},
    {"log","性能ログを保存 (CSV)"},{"export","書き出す"},{"autoStart","ゲーム検出時に開始"},
    {"sceneGuard","場面転換時は補間しない"},{"opacity","背景の不透明度 (%)"},{"backupAll","パスを含めてバックアップ"},
    {"restoreAll","複製として復元"},{"inputPage","入力とキー"},{"keys","ホットキー"},{"toggle","開始 / 停止"},
    {"osdKey","監視表示の切り替え"},{"registered","ホットキーを {0} 件登録しました"},{"disabled","ホットキー無効"},
    {"invalid","{0} は無効または予約済みです"},{"taken","{0} は使用中です"},{"allSettings","ゲーム設定"},
    {"monitor","性能監視"},{"osd","ゲーム内表示"},{"compact","簡易"},{"detail","詳細とグラフ"},{"off","オフ"},
    {"corner","位置"},{"tl","左上"},{"tr","右上"},{"bl","左下"},{"br","右下"},{"white","白"},{"mint","ミント"},
    {"amber","琥珀色"},{"hdr","HDR · scRGB（試験機能）"},{"clip","全画面時にカーソルをゲーム内に制限"},
    {"followRefresh","画面のリフレッシュレートに合わせる"},{"latency","最大待機枚数"},{"depth","取得バッファ数"},
    {"uniform","均等間隔"},{"responsive","応答優先"},{"screen","出力画面"},{"gameDisplay","ゲームに合わせる"},
    {"countdown","開始までの秒数（0 で無効）"},{"startingIn","{0} 秒後に開始します。ゲームに戻ってください。"},
    {"independent","個別描画 · 拡大後に合わせる"},{"pointer","カーソル設定"},
    {"engine.streamInit","フレーム生成処理の初期化に失敗しました"},{"saveFailed","設定を書き込めませんでした。"},
    {"engine.capture","映像を取得できませんでした。"},{"engine.pending","この設定はまだ利用できません。"},
};

std::string_view katakanaEnglish(std::string_view word) {
    static const Words gloss = {
        {"ゲーム","Game"},{"フレーム","Frame"},{"モデル","Model"},{"モード","Mode"},{"キャプチャ","Capture"},
        {"レンダリング","Rendering"},{"エンジン","Engine"},{"ウィンドウ","Window"},{"カーソル","Cursor"},
        {"テーマ","Theme"},{"ソフトウェア","Software"},{"ライセンス","License"},{"グラフ","Graph"},
        {"プロファイル","Profile"},{"バックアップ","Backup"},{"キー","Key"},{"ホットキー","Hotkey"},
        {"プリセット","Preset"},{"アルゴリズム","Algorithm"},{"サイズ","Size"},{"プレビュー","Preview"},
        {"ログ","Log"},{"バッファ","Buffer"},{"リフレッシュレート","Refresh rate"},{"ファイル","File"},
        {"ドラッグ","Drag"},{"パス","Path"},{"ドライバー","Driver"},{"アクティブ","Active"},
        {"システム","System"},{"ダーク","Dark"},{"ライト","Light"},{"カスタム","Custom"},{"バランス","Balance"},
        {"カジュアル","Casual"},{"ゲームウィンドウ","Game window"},{"ビデオメモリ","Video memory"},
        {"バイリニア","Bilinear"},{"バイキュービック","Bicubic"},{"ティアリング","Tearing"},
        {"デスクトップ","Desktop"},{"キャンセル","Cancel"},{"オフ","Off"},{"オン","On"},{"ミント","Mint"},
        {"ライブラリ","Library"},{"バージョン","Version"},{"ピクセル","Pixel"},{"アダプター","Adapter"},
        {"デバイス","Device"},{"タイムアウト","Timeout"},{"フレーム生成モデル","Frame generation model"},
        {"ドット","Dot"},
    };
    auto it = gloss.find(word);
    return it == gloss.end() ? std::string_view{} : it->second;
}

static std::string alternateVocabulary(std::string text) {
    static constexpr std::pair<std::string_view,std::string_view> terms[] = {
        {"配置文件","设定档"},{"配置","设定档"},{"设置","设定"},{"默认","预设"},
        {"窗口","视窗"},{"全屏","全萤幕"},{"屏幕","萤幕"},
        {"渲染","算绘"},{"显卡","显示卡"},{"显存","显示记忆体"},{"设备","装置"},{"驱动","驱动程式"},
        {"程序","程式"},{"软件","软体"},{"信息","资讯"},{"界面","介面"},{"文件","档案"},
        {"分辨率","解析度"},{"捕获","撷取"},{"帧率","影格率"},{"帧数","影格数"},{"插帧","补帧"},
        {"帧生成","影格生成"},{"可信帧","可信影格"},{"低帧","低影格"},{"刷新率","更新率"},{"刷新","重新整理"},
        {"缓冲","缓冲区"},{"性能","效能"},{"优化","最佳化"},
        {"算法","演算法"},{"锐化","锐利化"},{"像素","画素"},{"视频","影片"},{"光标","游标"},{"快捷键","快速键"},
        {"全局","全域"},{"鼠标","滑鼠"},{"日志","记录档"},{"加载","载入"},{"保存","储存"},
        {"导入","汇入"},{"导出","汇出"},{"恢复","还原"},{"绑定","系结"},
        {"支持","支援"},{"检测","侦测"},{"自定义","自订"},
        {"自适应","调适性"},{"兼容","相容"},{"许可","授权"},{"提交","送出"},
        {"重命名","重新命名"},{"副本","复本"},{"创建","建立"},
        {"新建","新增"},{"撤销","复原"},{"重做","取消复原"},{"重启","重新启动"},{"裁剪","裁切"},
        {"内存","记忆体"},{"会话","工作阶段"},{"字号","字型大小"},
    };
    for (auto [from,to] : terms) {
        for (size_t pos=0;(pos=text.find(from,pos))!=std::string::npos;pos+=to.size())
            text.replace(pos,from.size(),to);
    }
    return text;
}

std::string tr(std::string_view key) {
    const auto locale = activeLocale.load();
    if (locale == Locale::ja) {
        if (auto it=japanese.find(key);it!=japanese.end()) return std::string(it->second);
    }
    for (auto& row : dictionary) if (key == row.key) {
        if (!isChinese(locale)) return row.en;
        if (key == "terminology")
            return locale == Locale::zh_TW || locale == Locale::zh_TW2 ? "為正體中文啟用普通話支援" : row.zh;
        if (locale == Locale::zh_CN) return row.zh;
        if (locale == Locale::zh_CN2) return alternateVocabulary(row.zh);
        return traditionalText(locale == Locale::zh_TW ? alternateVocabulary(row.zh) : std::string(row.zh));
    }
    return std::string(key);
}
} // namespace chihaya
