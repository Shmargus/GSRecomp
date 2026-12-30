#pragma once
#include "launcher_game.h"
#include "launcher_text.h"
#include <iterator>
#include <string>
#include <utility>

namespace gsr_collection {

// One row per UiLanguage after System, in its order. SDL message boxes take
// UTF-8 directly.
struct CollectionPopupText {
    const char* build_title;
    const char* build_question;
    const char* build_both;
    const char* build_one;
    const char* build_retry;
    const char* save_title;
    const char* save_question;
    const char* save_convert;
    const char* save_skip;
    const char* build_single_question;
    const char* build_start;
    const char* build_cancel;
    const char* build_less_resources;
    const char* build_resource_notice;
    const char* build_play_after;
    const char* build_all_cores;  // Android only
};

inline constexpr CollectionPopupText kCollectionPopupText[] = {
    {
        "Game build",
        "{game} needs to be built before it can start.\n{other} needs building too.\n\nBuild both now?",
        "Build both", "Only this game", "The build did not finish. Please try again.",
        "Convert English save?",
        "An English save for {game} was found.\n\nWould you like to convert it to English?\n\n"
        "Only in-game saves are converted.\n"
        "F-key saves (F2, etc.) do NOT carry over.\n"
        "They stay available in their original language.\n\n"
        "Your characters will be moved to the nearest sanctuary.\n\n"
        "Your English save will be kept.\nSaved progress will be separate for each language.",
        "Convert save", "Start without it",
        "Build or rebuild {game}?", "Build game", "Cancel",
        "Use fewer system resources",
        "Limits the build to 50% of CPU and RAM.\nBuilding may take longer.\nOther apps use additional resources.",
        "Start the game when the build finishes",
        "Use all cores for faster building, uses more battery"
    },
    {
        "Preparar el juego",
        "Hay que preparar {game} antes de iniciarlo.\n{other} también necesita prepararse.\n\n¿Quieres preparar ambos ahora?",
        "Ambos", "Solo este juego", "La preparación no ha terminado. Inténtalo de nuevo.",
        "¿Convertir la partida en inglés?",
        "Se ha encontrado una partida en inglés de {game}.\n\n¿Quieres convertirla al español?\n\n"
        "Solo se convierten las partidas guardadas dentro del juego.\n"
        "Las partidas rápidas guardadas con las teclas F\n"
        "(F2, etc.) NO se transfieren.\n"
        "Se conservan para su idioma original.\n\n"
        "Tus personajes se trasladarán al santuario más cercano.\n\n"
        "Se conservará tu partida en inglés.\nCada idioma tendrá su propio progreso guardado.",
        "Convertir", "Iniciar sin ella",
        "¿Preparar o volver a preparar {game}?", "Preparar", "Cancelar",
        "Usar menos recursos del sistema",
        "Limita la preparación al 50% de CPU y RAM.\nPuede tardar más.\nLas otras aplicaciones usan recursos adicionales.",
        "Iniciar el juego al terminar la preparación",
        "Usar todos los núcleos para preparar más rápido (gasta más batería)"
    },
    {
        "Prepara il gioco",
        "Devi preparare {game} prima di avviarlo.\nAnche {other} deve essere preparato.\n\nVuoi prepararli entrambi ora?",
        "Entrambi", "Solo questo", "La preparazione non è terminata. Riprova.",
        "Convertire il salvataggio inglese?",
        "È stato trovato un salvataggio inglese di {game}.\n\nVuoi convertirlo in italiano?\n\n"
        "Si convertono solo i salvataggi effettuati nel gioco.\n"
        "I salvataggi rapidi con i tasti F (F2, ecc.)\n"
        "NON vengono trasferiti. Restano nella lingua originale.\n\n"
        "I personaggi saranno spostati al santuario più vicino.\n\n"
        "Il salvataggio inglese sarà conservato.\nOgni lingua avrà i propri progressi salvati.",
        "Converti", "Avvia senza",
        "Preparare o ricreare {game}?", "Prepara", "Annulla",
        "Usa meno risorse di sistema",
        "Limita la preparazione al 50% di CPU e RAM.\nPotrebbe richiedere più tempo.\nLe altre applicazioni usano risorse aggiuntive.",
        "Avvia il gioco al termine della preparazione",
        "Usa tutti i core per preparare più in fretta (consuma più batteria)"
    },
    {
        "Préparer le jeu",
        "Il faut préparer {game} avant de le lancer.\n{other} doit aussi être préparé.\n\nPréparer les deux maintenant ?",
        "Les deux", "Ce jeu", "La préparation n'a pas abouti. Réessayez.",
        "Convertir la sauvegarde anglaise ?",
        "Une sauvegarde anglaise de {game} a été trouvée.\n\nVoulez-vous la convertir en français ?\n\n"
        "Seules les sauvegardes faites dans le jeu sont converties.\n"
        "Les sauvegardes rapides avec les touches F (F2, etc.)\n"
        "NE sont PAS transférées.\n"
        "Elles restent disponibles dans leur langue d'origine.\n\n"
        "Vos personnages seront déplacés au sanctuaire le plus proche.\n\n"
        "Votre sauvegarde anglaise sera conservée.\nLa progression sera sauvegardée séparément pour chaque langue.",
        "Convertir", "Lancer sans",
        "Préparer ou recréer {game} ?", "Préparer", "Annuler",
        "Utiliser moins de ressources",
        "Limite la préparation à 50% du CPU et de la RAM.\nElle peut prendre plus de temps.\nLes autres applications utilisent aussi des ressources.",
        "Lancer le jeu une fois la préparation terminée",
        "Utiliser tous les cœurs pour préparer plus vite (consomme plus de batterie)"
    },
    {
        "Spiel erstellen",
        "{game} muss vor dem Start erstellt werden.\nAuch {other} muss erstellt werden.\n\nJetzt beide erstellen?",
        "Beide erstellen", "Nur dieses", "Das Spiel wurde nicht fertig erstellt. Bitte versuche es erneut.",
        "Englischen Spielstand umwandeln?",
        "Ein englischer Spielstand für {game} wurde gefunden.\n\nMöchtest du ihn ins Deutsche umwandeln?\n\n"
        "Nur Spielstände aus dem Spielmenü werden umgewandelt.\n"
        "Schnellspeicherstände per F-Taste (F2 usw.) werden\n"
        "NICHT übertragen. Sie bleiben in der ursprünglichen Sprache.\n\n"
        "Deine Charaktere werden zum nächsten Heiligtum gebracht.\n\n"
        "Dein englischer Spielstand bleibt erhalten.\nDer Fortschritt wird für jede Sprache getrennt gespeichert.",
        "Umwandeln", "Ohne starten",
        "{game} erstellen oder neu erstellen?", "Erstellen", "Abbrechen",
        "Weniger Systemressourcen nutzen",
        "Begrenzt den Build auf 50% CPU und RAM.\nDas Erstellen kann länger dauern.\nAndere Programme nutzen zusätzliche Ressourcen.",
        "Spiel nach dem Erstellen starten",
        "Alle Kerne für schnelleres Erstellen nutzen (verbraucht mehr Akku)"
    },
    {
        "Preparar o jogo",
        "{game} precisa ser preparado antes de iniciar.\n{other} também precisa ser preparado.\n\nPreparar ambos agora?",
        "Ambos", "Só este jogo", "A preparação não terminou. Tente novamente.",
        "Converter o save em inglês?",
        "Foi encontrado um save em inglês de {game}.\n\nQuer convertê-lo para português?\n\n"
        "Só são convertidos os saves feitos no jogo.\n"
        "Os saves rápidos pelas teclas F (F2 etc.)\n"
        "NÃO são transferidos.\n"
        "Eles continuam no idioma original.\n\n"
        "Seus personagens serão levados ao santuário mais próximo.\n\n"
        "Seu save em inglês será mantido.\nO progresso será salvo separadamente para cada idioma.",
        "Converter", "Iniciar sem",
        "Preparar ou preparar de novo {game}?", "Preparar", "Cancelar",
        "Usar menos recursos do sistema",
        "Limita a preparação a 50% de CPU e RAM.\nPode demorar mais.\nOutros aplicativos usam recursos adicionais.",
        "Iniciar o jogo quando a preparação terminar",
        "Usar todos os núcleos para preparar mais rápido (gasta mais bateria)"
    },
    {
        "Przygotowanie gry",
        "{game} musi zostać przygotowane przed uruchomieniem.\n{other} też wymaga przygotowania.\n\nPrzygotować oba teraz?",
        "Oba", "Tylko ta gra", "Przygotowanie nie zostało ukończone. Spróbuj ponownie.",
        "Przekonwertować zapis angielski?",
        "Znaleziono angielski zapis gry {game}.\n\nCzy przekonwertować go na polski?\n\n"
        "Konwertowane są tylko zapisy wykonane w grze.\n"
        "Szybkie zapisy klawiszami F (F2 itd.)\n"
        "NIE są przenoszone.\n"
        "Pozostają w oryginalnym języku.\n\n"
        "Postacie zostaną przeniesione do najbliższego sanktuarium.\n\n"
        "Twój angielski zapis zostanie zachowany.\nPostęp będzie zapisywany osobno dla każdego języka.",
        "Konwertuj", "Uruchom bez",
        "Przygotować lub przygotować ponownie {game}?", "Przygotuj", "Anuluj",
        "Używaj mniej zasobów systemu",
        "Ogranicza przygotowanie do 50% CPU i RAM.\nMoże potrwać dłużej.\nInne aplikacje zużywają dodatkowe zasoby.",
        "Uruchom grę po zakończeniu przygotowania",
        "Użyj wszystkich rdzeni, aby przygotować szybciej (zużywa więcej baterii)"
    },
    {
        "构建游戏",
        "需要先构建 {game} 才能开始。\n{other} 也需要构建。\n\n现在构建两个吗？",
        "构建两个", "只构建这个", "构建没有完成，请重试。",
        "转换英文存档？",
        "发现了 {game} 的英文存档。\n\n要把它转换过来吗？\n\n"
        "只转换游戏内存档。\n"
        "F 键快捷存档（F2 等）不会转移，\n"
        "会保留在原来的语言下。\n\n"
        "角色会被移动到最近的圣所。\n\n"
        "英文存档会保留。\n每种语言的进度分开保存。",
        "转换存档", "不转换直接开始",
        "构建或重新构建 {game}？", "构建游戏", "取消",
        "使用更少的系统资源",
        "把构建限制在 50% CPU 和内存。\n构建可能需要更久。\n其他应用会占用额外资源。",
        "构建完成后启动游戏",
        "使用全部核心加快构建（更耗电）"
    },
    {
        "ゲームのビルド",
        "{game}を始めるには、先にビルドが必要です。\n{other}もビルドが必要です。\n\n今、両方ビルドしますか？",
        "両方ビルド", "このゲームだけ", "ビルドが完了しませんでした。もう一度お試しください。",
        "英語版のセーブを変換しますか？",
        "{game}の英語版のセーブが見つかりました。\n\n日本語版に変換しますか？\n\n"
        "変換されるのは、ゲーム内のセーブだけです。\n"
        "Fキーのクイックセーブ（F2など）は引き継がれません。\n"
        "元の言語ではそのまま使えます。\n\n"
        "キャラクターは最寄りの聖域に移動します。\n\n"
        "英語版のセーブは残ります。\n進行状況は言語ごとに別々に保存されます。",
        "変換する", "変換せずに開始",
        "{game}をビルドしますか？", "ビルド", "キャンセル",
        "使用するシステム資源を減らす",
        "ビルドのCPUとメモリの使用を50%に制限します。\n時間が長くかかることがあります。\nほかのアプリは別に資源を使います。",
        "ビルドが終わったらゲームを始める",
        "すべてのコアで速くビルドする（電池の消費が増えます）"
    }
};
static_assert(std::size(kCollectionPopupText) == gsr_launcher::kUiLanguages - 1);

inline const CollectionPopupText& popup_text_in(gsr_launcher::UiLanguage language) {
    return kCollectionPopupText[static_cast<int>(language) - 1];
}
// The build windows speak the launcher's language.
inline const CollectionPopupText& build_popup_text() {
    return popup_text_in(gsr_launcher::effective_language());
}
// The save conversion speaks the language it converts to: its text names it.
inline const CollectionPopupText& save_popup_text(int game, int revision) {
    const std::string code = gsr_launcher::kGames[game].rom_codes[revision];
    const auto language = code == "cn" || code == "dcd" || code == "dcs"
                              ? gsr_launcher::UiLanguage::Chinese
                              : gsr_launcher::language_from_code(code);
    return popup_text_in(language == gsr_launcher::UiLanguage::System ? gsr_launcher::UiLanguage::English : language);
}

inline std::string popup_game_names(std::string message, int game) {
    for (const auto& token : {std::pair{"{game}", game}, std::pair{"{other}", 1 - game}}) {
        const auto at = message.find(token.first);
        if (at != std::string::npos)
            message.replace(at, std::char_traits<char>::length(token.first), gsr_launcher::lt(gsr_launcher::kGames[token.second].stem));
    }
    return message;
}

}  // namespace gsr_collection
