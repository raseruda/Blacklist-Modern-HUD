#include "localization.hpp"
#include "config.hpp"
#include "logger.hpp"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

namespace
{
    ModLanguage g_DetectedLanguage = ModLanguage::EN;
    std::once_flag g_DetectOnce;

    std::string ToLowerAscii(std::string s)
    {
        for (char& ch : s)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }

    ModLanguage MapLanguageToken(std::string tok)
    {
        tok = ToLowerAscii(tok);
        while (!tok.empty() && (tok.back() == '\r' || tok.back() == '\n' || tok.back() == ' ' || tok.back() == '\t'))
            tok.pop_back();

        if (tok == "por" || tok == "ptb" || tok == "pt-br" || tok == "pt_br" || tok == "brazilian" || tok == "portuguese")
            return ModLanguage::PT_BR;
        if (tok == "eng" || tok == "int" || tok == "en" || tok == "en-us" || tok == "english")
            return ModLanguage::EN;
        if (tok == "deu" || tok == "ger" || tok == "de" || tok == "german")
            return ModLanguage::DE;
        if (tok == "fra" || tok == "fre" || tok == "fr" || tok == "french")
            return ModLanguage::FR;
        if (tok == "ita" || tok == "it" || tok == "italian")
            return ModLanguage::IT;
        if (tok == "esp" || tok == "spa" || tok == "es" || tok == "es-es" || tok == "spanish")
            return ModLanguage::ES;
        if (tok == "cht" || tok == "zht" || tok == "tcn" || tok == "zh-tw" || tok == "tchinese" || tok == "traditionalchinese")
            return ModLanguage::ZH_TW;
        if (tok == "rus" || tok == "ru" || tok == "russian")
            return ModLanguage::RU;
        if (tok == "jpn" || tok == "jap" || tok == "ja" || tok == "japanese")
            return ModLanguage::JA;
        if (tok == "pol" || tok == "pl" || tok == "polish")
            return ModLanguage::PL;
        if (tok == "dan" || tok == "da" || tok == "danish")
            return ModLanguage::DA;
        if (tok == "nld" || tok == "dut" || tok == "nl" || tok == "dutch")
            return ModLanguage::NL;
        if (tok == "nor" || tok == "nob" || tok == "nno" || tok == "no" || tok == "norwegian")
            return ModLanguage::NO;
        if (tok == "swe" || tok == "sv" || tok == "swedish")
            return ModLanguage::SV;
        if (tok == "hun" || tok == "hu" || tok == "hungarian")
            return ModLanguage::HU;
        if (tok == "cze" || tok == "ces" || tok == "cs" || tok == "czech")
            return ModLanguage::CS;

        return ModLanguage::Auto;
    }

    bool ReadRegistryGameLanguage(ModLanguage& outLang, std::string& outToken)
    {
        static constexpr REGSAM kFlags[] = { KEY_READ | KEY_WOW64_32KEY, KEY_READ | KEY_WOW64_64KEY };
        for (REGSAM sam : kFlags)
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Ubisoft\\Splinter Cell Blacklist", 0, sam, &hKey) == ERROR_SUCCESS)
            {
                wchar_t buf[64]{};
                DWORD cb = sizeof(buf);
                DWORD type = 0;
                LSTATUS st = RegQueryValueExW(hKey, L"gameLanguage", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb);
                RegCloseKey(hKey);
                if (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0])
                {
                    char narrow[64]{};
                    WideCharToMultiByte(CP_UTF8, 0, buf, -1, narrow, sizeof(narrow), nullptr, nullptr);
                    outToken = narrow;
                    ModLanguage mapped = MapLanguageToken(outToken);
                    if (mapped != ModLanguage::Auto)
                    {
                        outLang = mapped;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool ReadSteamManifestLanguage(ModLanguage& outLang, std::string& outToken)
    {
        if (Globals::ExeDir.empty())
            return false;
        std::filesystem::path acf = Globals::ExeDir / L".." / L".." / L".." / L".." / L"appmanifest_235600.acf";
        std::error_code ec;
        if (!std::filesystem::exists(acf, ec))
            return false;

        std::ifstream f(acf);
        if (!f)
            return false;

        std::string line;
        while (std::getline(f, line))
        {
            std::string low = ToLowerAscii(line);
            auto pos = low.find("\"language\"");
            if (pos == std::string::npos)
                continue;
            auto q1 = line.find('"', pos + 10);
            if (q1 == std::string::npos)
                continue;
            auto q2 = line.find('"', q1 + 1);
            if (q2 == std::string::npos)
                continue;
            outToken = line.substr(q1 + 1, q2 - q1 - 1);
            ModLanguage mapped = MapLanguageToken(outToken);
            if (mapped != ModLanguage::Auto)
            {
                outLang = mapped;
                return true;
            }
        }
        return false;
    }

    ModLanguage MapWindowsUILanguage()
    {
        LANGID lid = GetUserDefaultUILanguage();
        switch (PRIMARYLANGID(lid))
        {
        case LANG_PORTUGUESE: return ModLanguage::PT_BR;
        case LANG_GERMAN:     return ModLanguage::DE;
        case LANG_FRENCH:     return ModLanguage::FR;
        case LANG_ITALIAN:    return ModLanguage::IT;
        case LANG_SPANISH:    return ModLanguage::ES;
        case LANG_CHINESE:    return ModLanguage::ZH_TW;
        case LANG_RUSSIAN:    return ModLanguage::RU;
        case LANG_JAPANESE:   return ModLanguage::JA;
        case LANG_POLISH:     return ModLanguage::PL;
        case LANG_DANISH:     return ModLanguage::DA;
        case LANG_DUTCH:      return ModLanguage::NL;
        case LANG_NORWEGIAN:  return ModLanguage::NO;
        case LANG_SWEDISH:    return ModLanguage::SV;
        case LANG_HUNGARIAN:  return ModLanguage::HU;
        case LANG_CZECH:      return ModLanguage::CS;
        default:              return ModLanguage::EN;
        }
    }

    constexpr std::array<const char*, 16> kNativeLangNames = {
        "Português (Brasil)",
        "English",
        "Deutsch",
        "Français",
        "Italiano",
        "Español (España)",
        "繁體中文",
        "Русский",
        "日本語",
        "Polski",
        "Dansk",
        "Nederlands",
        "Norsk",
        "Svenska",
        "Magyar",
        "Čeština"
    };

    const std::array<UiStrings, 16> kAllStrings = {{
        // 1. Português (Brasil)
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Resolução: %dx%d (%.2f:1)  |  VFS: %s",
            "Coexistência FusionFix",
            "Ativo (Memória)",
            "Automático (Idioma do Jogo)",

            "IDIOMA DO MOD",
            "Idioma da Interface",
            "Define o idioma dos menus do mod. Por padrão, detecta automaticamente o idioma instalado do Splinter Cell: Blacklist.",
            "Idioma do Jogo Detectado: %s",

            "ULTRAWIDE & CÂMERA (FOV)",
            "FusionFix detectado: projeção Ultrawide delegada ao FusionFix.",
            "Ativar Suporte Nativo Ultrawide e Proporção",
            "Remove barras pretas (letterbox/pillarbox) em 21:9/32:9, preserva menus e pausa em tela cheia e aplica FOV horizontal Hor+.",
            "Ancoragem da HUD",
            "Controla onde a HUD é posicionada em monitores Ultrawide: centralizada em 16:9, alinhada às bordas da tela ou com zona personalizada.",
            { "Modo 16:9 (HUD Centralizada)", "Modo 21:9 / Nativo (Extremidades da Tela)", "Customizado (Zona Segura Horizontal)" },
            "Proporção Segura da HUD",
            "Ajusta a largura máxima permitida para os elementos dos cantos da HUD quando a ancoragem Customizada estiver selecionada.",
            "Multiplicador de FOV (Gameplay)",
            "Aumenta ou reduz o campo de visão (FOV) mantendo suavidade durante cobertura, agachamento, mira e corridas.",

            "MIRAS MODERNAS HD",
            "Estilo da Mira",
            "Substitui a mira 720p original por miras vetoriais HD preenchidas que mudam de cor ao mirar em inimigos (vermelho) ou aliados (verde).",
            { "Minimalista Preenchida (HD - Muda de Cor)", "Mira Circular em Cruz (HD - Muda de Cor)", "Apenas Ponto Central (HD - Muda de Cor)", "Original (720p)" },
            "Escala da Mira",
            "Ajusta o tamanho da mira selecionada (tanto nas miras vetoriais HD quanto na mira original).",

            "REDIMENSIONAMENTO E POSIÇÃO DA HUD",
            "Escala Geral da HUD",
            "Multiplicador mestre aplicado em conjunto aos elementos principais da HUD (radar, gadgets, munição, hostis e ícones 3D).",
            "Radar / Minimapa",
            "Controla independentemente o tamanho do radar e do minimapa tático no canto da tela.",
            "Gadgets, Armas e Munição",
            "Ajusta o tamanho dos painéis de seleção de gadgets, armas equipadas, medidores e indicador de Executar.",
            "Contador de Hostis e Objetivos",
            "Dimensiona o painel de objetivos da missão, progresso de hordas/ondas e barras de pontuação.",
            "Ícones de Interação 3D (Mundo)",
            "Controla o tamanho dos avisos de cobertura, interação no cenário, detecção e reanimação no mundo 3D.",
            "Textos, Notificações e Menus",
            "Escala caixas de diálogo, tutoriais, alertas, faixa de controle e telas de menu e pausa.",

            "LEGENDAS & FONTES 4K",
            "Tamanho das Legendas",
            "Altera o tamanho das legendas de forma independente, preservando 100% da acentuação e alfabetos originais de todos os idiomas.",
            "Posição Vertical (Margem)",
            "Move as legendas para cima (valores negativos) ou mais perto da borda inferior (valores positivos).",
            "Cache de Fontes 4K Suavizado (Anti-Aliasing)",
            "Eleva o cache de glifos do Scaleform para 4K com suavização de bordas (requer reiniciar o jogo para efeito completo).",

            "CONTROLES MODERNOS (ICONES HD)",
            "Estilo dos Botões",
            "Troca instantaneamente na VRAM os ícones dos botões de Xbox 360 por ícones HD modernos de Xbox Series X|S ou PlayStation 5 DualSense.",
            { "Auto-Detectar", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Controle Detectado: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Xbox / XInput Padrão",

            "Restaurar Padrões",
            "Salvar Agora",
            "[HOME] Fechar Menu"
        },

        // 2. English
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Resolution: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix Coexistence",
            "Active (Memory)",
            "Auto (Game Language)",

            "MOD LANGUAGE",
            "Interface Language",
            "Selects the mod menu language. By default, automatically matches your installed Splinter Cell: Blacklist language.",
            "Detected Game Language: %s",

            "ULTRAWIDE & CAMERA (FOV)",
            "FusionFix detected: Ultrawide projection is delegated to FusionFix.",
            "Enable Native Ultrawide & Aspect Ratio Fix",
            "Removes 21:9/32:9 letterbox/pillarbox bars, keeps Pause/SMI menus full-screen, and enables Hor+ horizontal FOV scaling.",
            "HUD Anchoring",
            "Controls where corner HUD elements anchor on Ultrawide displays: 16:9 centered, screen edges, or a custom horizontal safe zone.",
            { "16:9 Mode (Centered HUD)", "21:9 / Native Mode (Screen Edges)", "Custom (Horizontal Safe Zone)" },
            "Custom HUD Safe Aspect",
            "Sets the maximum aspect width used by corner HUD elements when Custom anchoring is active.",
            "Gameplay FOV Multiplier",
            "Widens or narrows camera Field of View while keeping cover, crouch, and aiming transitions smooth.",

            "HD MODERN RETICLES",
            "Reticle Style",
            "Replaces the low-res 720p crosshair with crisp solid-filled HD reticles that turn red on enemies and green on friendlies.",
            { "Minimalist Filled (HD - Color Shift)", "Circle Crosshair (HD - Color Shift)", "Center Dot Only (HD - Color Shift)", "Original (720p)" },
            "Reticle Scale",
            "Adjusts the size of both custom HD vector reticles and the original in-game reticle.",

            "GRANULAR HUD SCALING",
            "Global HUD Scale",
            "Master scale multiplier combined with individual HUD groups (radar, gadgets, ammo, objectives, and 3D prompts).",
            "Radar / Minimap",
            "Independently scales the tactical radar and minimap display.",
            "Gadgets, Weapons & Ammo",
            "Scales weapon panels, gadget counters, ammo readouts, and Mark & Execute indicators.",
            "Hostiles & Objectives",
            "Scales mission objective trackers, wave progress, and scoreboard bars.",
            "3D World Interaction Icons",
            "Scales in-world prompts such as cover-to-cover, contextual interact, detection meters, and revive icons.",
            "Texts, Notifications & Menus",
            "Scales tutorial popups, dialog boxes, notifications, control ribbons, and pause/menu overlays.",

            "SUBTITLES & 4K FONT CACHE",
            "Subtitle Size",
            "Scales dialog subtitles independently while preserving full accent marks and characters across all supported languages.",
            "Vertical Position (Margin)",
            "Shifts subtitles higher on screen (negative values) or closer to the bottom edge (positive values).",
            "Anti-Aliased 4K Font Cache (EdgeAA)",
            "Upgrades Scaleform glyph textures to smooth 4K subpixel anti-aliased rendering (restart recommended for full effect).",

            "MODERN CONTROLLER ICONS (HD)",
            "Button Prompt Style",
            "Hot-swaps controller prompts in VRAM between modern Xbox Series X|S, PlayStation 5 DualSense, or original Xbox 360 icons.",
            { "Auto-Detect", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Detected Controller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standard Xbox / XInput",

            "Restore Defaults",
            "Save Now",
            "[HOME] Close Menu"
        },

        // 3. Deutsch
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Auflösung: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix-Koexistenz",
            "Aktiv (Speicher)",
            "Automatisch (Spielsprache)",

            "MOD-SPRACHE",
            "Oberflächensprache",
            "Wählt die Sprache des Mod-Menüs. Standardmäßig wird die installierte Sprache von Splinter Cell: Blacklist automatisch erkannt.",
            "Erkannte Spielsprache: %s",

            "ULTRAWIDE & KAMERA (FOV)",
            "FusionFix erkannt: Ultrawide-Projektion wird an FusionFix delegiert.",
            "Natives Ultrawide & Seitenverhältnis aktivieren",
            "Entfernt schwarze Balken in 21:9/32:9, hält Pausenmenüs im Vollbild und aktiviert horizontale Hor+-FOV-Skalierung.",
            "HUD-Verankerung",
            "Bestimmt die Ausrichtung der HUD-Elemente auf Ultrawide-Monitoren: 16:9 zentriert, Bildschirmränder oder benutzerdefiniert.",
            { "16:9-Modus (HUD zentriert)", "21:9 / Nativ (Bildschirmränder)", "Benutzerdefiniert (Horizontale Zone)" },
            "Benutzerdefiniertes HUD-Seitenverhältnis",
            "Legt das maximale Seitenverhältnis für äußere HUD-Elemente im benutzerdefinierten Modus fest.",
            "Gameplay-FOV-Multiplikator",
            "Passt das Sichtfeld (FOV) im Spiel unter Beibehaltung weicher Übergänge bei Deckung, Ducken und Zielen an.",

            "MODERNE HD-FADENKREUZE",
            "Fadenkreuz-Stil",
            "Ersetzt das alte 720p-Fadenkreuz durch scharfe, gefüllte HD-Fadenkreuze mit Farbwechsel bei Feinden (Rot) und Verbündeten (Grün).",
            { "Minimalistisch Gefüllt (HD - Farbwechsel)", "Kreis-Fadenkreuz (HD - Farbwechsel)", "Nur Mittelpunkt (HD - Farbwechsel)", "Original (720p)" },
            "Fadenkreuz-Größe",
            "Skaliert sowohl die benutzerdefinierten HD-Vektorfadenkreuze als auch das Original-Fadenkreuz.",

            "GRANULARE HUD-SKALIERUNG",
            "Allgemeine HUD-Größe",
            "Hauptskalierungsfaktor für alle HUD-Bereiche (Radar, Gadgets, Munition, Ziele und 3D-Symbole).",
            "Radar / Minimap",
            "Passt die Größe von Radar und taktischer Minimap unabhängig an.",
            "Gadgets, Waffen & Munition",
            "Skaliert Waffenanzeigen, Gadgets, Munitionszähler und Markieren-&-Ausführen-Symbole.",
            "Feindzähler & Missionsziele",
            "Skaliert Missionsziele, Wellenfortschritt und Punktetafeln.",
            "3D-Welt-Interaktionssymbole",
            "Skaliert 3D-Hinweise wie Deckungswechsel, Interaktionen, Entdeckungsanzeigen und Wiederbelebung.",
            "Texte, Hinweise & Menüs",
            "Skaliert Tutorial-Einblendungen, Meldungsfelder, Steuerungsleisten sowie Pausenmenüs.",

            "UNTERTITEL & 4K-SCHRIFTCACHE",
            "Untertitelgröße",
            "Skaliert Untertitel separat bei voller Beibehaltung aller Sonderzeichen und Zeichensätze in allen Sprachen.",
            "Vertikale Position (Rand)",
            "Verschiebt Untertitel höher ins Bild (negative Werte) oder näher an den unteren Rand (positive Werte).",
            "Geglätteter 4K-Schriftcache (Anti-Aliasing)",
            "Erhöht den Scaleform-Glyphencache auf 4K mit Kantenglättung (Neustart für vollen Effekt empfohlen).",

            "MODERNE CONTROLLER-SYMBOLE (HD)",
            "Tasten-Stil",
            "Tauscht Controller-Tastensymbole direkt im VRAM zwischen Xbox Series X|S, PlayStation 5 DualSense und Xbox 360.",
            { "Auto-Erkennung", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Erkannter Controller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standard Xbox / XInput",

            "Standardwerte",
            "Jetzt speichern",
            "[HOME] Menü schließen"
        },

        // 4. Français
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API : %s  |  Résolution : %dx%d (%.2f:1)  |  VFS : %s",
            "Coexistence FusionFix",
            "Actif (Mémoire)",
            "Automatique (Langue du jeu)",

            "LANGUE DU MOD",
            "Langue de l'interface",
            "Choisit la langue du menu du mod. Par défaut, détecte automatiquement la langue de Splinter Cell: Blacklist.",
            "Langue du jeu détectée : %s",

            "ULTRAWIDE & CAMÉRA (FOV)",
            "FusionFix détecté : la projection Ultrawide est déléguée à FusionFix.",
            "Activer le support natif Ultrawide",
            "Supprime les bandes noires en 21:9/32:9, garde les menus de pause en plein écran et applique un FOV horizontal Hor+.",
            "Ancrage du HUD",
            "Définit le positionnement du HUD sur écran large : centré 16:9, bords de l'écran ou zone personnalisée.",
            { "Mode 16:9 (HUD centré)", "Mode 21:9 / Natif (Bords de l'écran)", "Personnalisé (Zone horizontale)" },
            "Format de zone sûre du HUD",
            "Règle la largeur maximale des éléments dans les coins en mode d'ancrage personnalisé.",
            "Multiplicateur de FOV (Jeu)",
            "Élargit ou réduit le champ de vision tout en conservant des transitions fluides à couvert, accroupi et en visée.",

            "RÉTICULES MODERNES HD",
            "Style de réticule",
            "Remplace le réticule 720p par des réticules HD pleins et nets qui passent au rouge sur les ennemis et au vert sur les alliés.",
            { "Minimaliste plein (HD - Couleur dynamique)", "Viseur circulaire en croix (HD - Couleur)", "Point central uniquement (HD - Couleur)", "Original (720p)" },
            "Échelle du réticule",
            "Ajuste la taille des réticules vectoriels HD ou du réticule d'origine.",

            "TAILLE DU HUD GRANULAIRE",
            "Échelle globale du HUD",
            "Multiplicateur principal appliqué à l'ensemble du HUD (radar, gadgets, munitions, objectifs et icônes 3D).",
            "Radar / Minicarte",
            "Redimensionne indépendamment le radar et la minicarte tactique.",
            "Gadgets, Armes et Munitions",
            "Ajuste la taille des panneaux d'équipement, munitions et indicateurs d'Exécution.",
            "Compteur d'hostiles et Objectifs",
            "Redimensionne les objectifs de mission, la progression des vagues et les barres de score.",
            "Icônes d'interaction 3D (Monde)",
            "Ajuste les icônes 3D dans le décor : couverture à couverture, interactions, détection et réanimation.",
            "Textes, Notifications et Menus",
            "Redimensionne les tutoriels, boîtes de message, bandeaux de commandes et menus de pause.",

            "SOUS-TITRES & CACHE POLICES 4K",
            "Taille des sous-titres",
            "Modifie la taille des sous-titres séparément en préservant 100 % des accents et caractères de toutes les langues.",
            "Position verticale (Marge)",
            "Monte les sous-titres (valeurs négatives) ou les rapproche du bord inférieur (valeurs positives).",
            "Cache de polices 4K lissé (Anti-Aliasing)",
            "Passe le cache Scaleform en 4K avec lissage des contours (redémarrage conseillé pour un effet complet).",

            "ICÔNES MANETTE MODERNES (HD)",
            "Style des boutons",
            "Remplace instantanément en VRAM les touches Xbox 360 par des icônes HD Xbox Series X|S ou PlayStation 5 DualSense.",
            { "Détection auto", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Manette détectée : %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Xbox / XInput standard",

            "Réinitialiser",
            "Sauvegarder",
            "[HOME] Fermer le menu"
        },

        // 5. Italiano
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Risoluzione: %dx%d (%.2f:1)  |  VFS: %s",
            "Coesistenza FusionFix",
            "Attivo (Memoria)",
            "Automatico (Lingua del gioco)",

            "LINGUA DEL MOD",
            "Lingua dell'interfaccia",
            "Imposta la lingua del menu del mod. Di predefinito rileva automaticamente la lingua di Splinter Cell: Blacklist.",
            "Lingua del gioco rilevata: %s",

            "ULTRAWIDE & TELECAMERA (FOV)",
            "FusionFix rilevato: proiezione Ultrawide delegata a FusionFix.",
            "Attiva supporto nativo Ultrawide",
            "Rimuove le bande nere in 21:9/32:9, mantiene i menu di pausa a schermo intero e abilita il FOV orizzontale Hor+.",
            "Ancoraggio HUD",
            "Sceglie dove ancorare l'HUD su schermi Ultrawide: centrato 16:9, ai bordi o in una zona sicura personalizzata.",
            { "Modalità 16:9 (HUD centrato)", "Modalità 21:9 / Nativa (Bordi schermo)", "Personalizzata (Zona orizzontale)" },
            "Proporzione sicura dell'HUD",
            "Imposta la larghezza massima per gli elementi agli angoli in modalità personalizzata.",
            "Moltiplicatore FOV (Gameplay)",
            "Regola il campo visivo (FOV) mantenendo fluide le transizioni in copertura, accovacciamento e mira.",

            "MIRINI MODERNI HD",
            "Stile mirino",
            "Sostituisce il mirino 720p con mirini vettoriali HD pieni che cambiano colore su nemici (rosso) e alleati (verde).",
            { "Minimalista pieno (HD - Cambio colore)", "Mirino circolare a croce (HD - Cambio colore)", "Solo punto centrale (HD - Cambio colore)", "Originale (720p)" },
            "Scala del mirino",
            "Regola la dimensione sia dei mirini HD vettoriali che del mirino originale.",

            "RIDIMENSIONAMENTO GRANULARE HUD",
            "Scala generale HUD",
            "Fattore principale applicato insieme a tutti i gruppi HUD (radar, gadget, munizioni, obiettivi e icone 3D).",
            "Radar / Minimappa",
            "Ridimensiona separatamente il radar e la minimappa tattica.",
            "Gadget, Armi e Munizioni",
            "Regola la dimensione dei pannelli armi, gadget, munizioni e indicatori Esecuzione.",
            "Contatore ostili e Obiettivi",
            "Ridimensiona gli obiettivi della missione, il progresso delle ondate e le barre punteggio.",
            "Icone interazione 3D (Mondo)",
            "Regola gli avvisi 3D nel mondo di gioco: copertura, interazioni, rilevamento e rianimazione.",
            "Testi, Notifiche e Menu",
            "Ridimensiona tutorial, finestre di dialogo, notifiche, nastri comandi e menu di pausa.",

            "SOTTOTITOLI & CACHE FONT 4K",
            "Dimensione sottotitoli",
            "Ridimensiona i sottotitoli in modo indipendente preservando accenti e caratteri di tutte le lingue.",
            "Posizione verticale (Margine)",
            "Sposta i sottotitoli più in alto (valori negativi) o più vicino al bordo inferiore (valori positivi).",
            "Cache font 4K con Anti-Aliasing",
            "Aggiorna la cache dei glifi Scaleform a 4K con bordi smussati (riavvio consigliato per effetto completo).",

            "ICONE CONTROLLER MODERNE (HD)",
            "Stile pulsanti",
            "Sostituisce istantaneamente in VRAM i tasti Xbox 360 con icone HD di Xbox Series X|S o PlayStation 5 DualSense.",
            { "Rileva automaticamente", "Xbox Series X|S", "PlayStation 5 DualSense", "Originale (Xbox 360)" },
            "Controller rilevato: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Xbox / XInput standard",

            "Ripristina",
            "Salva ora",
            "[HOME] Chiudi menu"
        },

        // 6. Español (España)
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Resolución: %dx%d (%.2f:1)  |  VFS: %s",
            "Coexistencia FusionFix",
            "Activo (Memoria)",
            "Automático (Idioma del juego)",

            "IDIOMA DEL MOD",
            "Idioma de la interfaz",
            "Selecciona el idioma del menú del mod. Por defecto detecta automáticamente el idioma de Splinter Cell: Blacklist.",
            "Idioma del juego detectado: %s",

            "ULTRAWIDE Y CÁMARA (FOV)",
            "FusionFix detectado: la proyección Ultrawide se delega a FusionFix.",
            "Activar soporte nativo Ultrawide",
            "Elimina barras negras en 21:9/32:9, mantiene la pausa a pantalla completa y aplica un FOV horizontal Hor+.",
            "Anclaje del HUD",
            "Controla dónde se ancla el HUD en monitores Ultrawide: centrado en 16:9, en los bordes o en una zona segura.",
            { "Modo 16:9 (HUD centrado)", "Modo 21:9 / Nativo (Bordes de pantalla)", "Personalizado (Zona segura)" },
            "Proporción segura del HUD",
            "Define el ancho máximo para los elementos de las esquinas en el modo de anclaje personalizado.",
            "Multiplicador de FOV (Juego)",
            "Ajusta el campo de visión manteniendo transiciones suaves al cubrirse, agacharse o apuntar.",

            "RETÍCULAS MODERNAS HD",
            "Estilo de retícula",
            "Sustituye la mira 720p por retículas vectoriales HD rellenas que cambian a rojo sobre enemigos y verde sobre aliados.",
            { "Minimalista rellena (HD - Cambio de color)", "Mira circular en cruz (HD - Cambio de color)", "Solo punto central (HD - Cambio de color)", "Original (720p)" },
            "Escala de la retícula",
            "Ajusta el tamaño tanto de las retículas vectoriales HD como de la mira original.",

            "ESCALADO GRANULAR DEL HUD",
            "Escala global del HUD",
            "Multiplicador maestro combinado con los demás grupos del HUD (radar, dispositivos, munición, objetivos e iconos 3D).",
            "Radar / Minimapa",
            "Escala de forma independiente el radar y el minimapa táctico.",
            "Dispositivos, Armas y Munición",
            "Ajusta el tamaño de armas, dispositivos, contadores de munición e indicador de Ejecutar.",
            "Hostiles y Objetivos",
            "Escala los objetivos de misión, progreso de oleadas y marcadores de puntuación.",
            "Iconos de interacción 3D (Mundo)",
            "Escala los avisos en el mundo 3D: cobertura, interacciones, detección y reanimación.",
            "Textos, Notificaciones y Menús",
            "Escala tutoriales, cuadros de diálogo, alertas, cinta de controles y menús de pausa.",

            "SUBTÍTULOS Y CACHÉ FUENTES 4K",
            "Tamaño de los subtítulos",
            "Escala los subtítulos por separado conservando al 100 % tildes y caracteres de todos los idiomas.",
            "Posición vertical (Margen)",
            "Sube los subtítulos (valores negativos) o los acerca al borde inferior (valores positivos).",
            "Caché de fuentes 4K suavizada (Anti-Aliasing)",
            "Eleva la caché de glifos de Scaleform a 4K con suavizado de bordes (se recomienda reiniciar para efecto total).",

            "ICONOS DE MANDO MODERNOS (HD)",
            "Estilo de botones",
            "Intercambia al instante en VRAM los iconos de Xbox 360 por iconos HD de Xbox Series X|S o PlayStation 5 DualSense.",
            { "Detección automática", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Mando detectado: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Xbox / XInput estándar",

            "Restaurar",
            "Guardar ahora",
            "[HOME] Cerrar menú"
        },

        // 7. 繁體中文
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  解析度: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix 共存模式",
            "啟用 (記憶體)",
            "自動 (偵測遊戲語言)",

            "模組語言",
            "介面語言",
            "選擇模組選單語言。預設會自動偵測《縱橫諜海：黑名單》目前的遊戲語言。",
            "偵測到的遊戲語言：%s",

            "超寬螢幕與視野 (FOV)",
            "偵測到 FusionFix：超寬螢幕投影將交由 FusionFix 處理。",
            "啟用原生超寬螢幕與比例修正",
            "移除 21:9/32:9 黑邊，讓暫停選單維持全螢幕顯示，並套用 Hor+ 水平視野比例。",
            "HUD 錨點位置",
            "控制超寬螢幕下 HUD 的對齊方式：16:9 置中、貼齊螢幕兩側邊緣，或自訂安全區。",
            { "16:9 模式 (HUD 置中)", "21:9 / 原生模式 (螢幕邊緣)", "自訂 (水平安全區)" },
            "自訂 HUD 安全區比例",
            "在自訂錨點模式下，限制角落 HUD 元素的最大水平寬度比例。",
            "視野倍率 (遊戲FOV)",
            "調整遊戲中的鏡頭視野 (FOV)，同時保持掩護、蹲伏與瞄準時的平滑過渡。",

            "HD 現代化準星",
            "準星樣式",
            "以高解析實心向量準星取代 720p 舊準星，瞄準敵人會變紅、友軍會變綠。",
            { "極簡實心準星 (HD - 變色)", "圓形十字準星 (HD - 變色)", "僅中心點 (HD - 變色)", "原始 (720p)" },
            "準星縮放",
            "同時調整自訂 HD 向量準星與原始準星的顯示大小。",

            "HUD 分項縮放",
            "全域 HUD 縮放",
            "套用於所有主要 HUD 群組（雷達、裝備、彈藥、目標與 3D 圖示）的總縮放倍率。",
            "雷達 / 小地圖",
            "獨立調整戰術雷達與小地圖的大小。",
            "裝備、武器與彈藥",
            "調整武器面板、裝備數量、彈藥與處決標記指示器的大小。",
            "敵人數量與任務目標",
            "調整任務目標清單、波次進度與計分條的顯示比例。",
            "3D 場景互動圖示",
            "調整掩護提示、場景互動、偵測警報與救援等 3D 世界圖示大小。",
            "文字、通知與選單",
            "調整教學提示、對話方塊、通知、按鍵列與暫停選單的縮放大小。",

            "字幕與 4K 字體快取",
            "字幕大小",
            "獨立縮放對話字幕大小，完整保留各國語言字元與標點。",
            "垂直位置 (邊距)",
            "負值會將字幕往上移動，正值則會讓字幕更靠近螢幕底部。",
            "4K 抗鋸齒字體快取 (EdgeAA)",
            "將 Scaleform 字體快取提升至 4K 並啟用平滑抗鋸齒（建議重啟遊戲以達完整效果）。",

            "現代化手把圖示 (HD)",
            "按鍵圖示樣式",
            "透過 VRAM 即時熱切換手把按鍵圖示：Xbox Series X|S、PS5 DualSense 或原版 Xbox 360。",
            { "自動偵測", "Xbox Series X|S", "PlayStation 5 DualSense", "原始 (Xbox 360)" },
            "偵測到的手把：%s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "標準 Xbox / XInput",

            "重設預設值",
            "立即儲存",
            "[HOME] 關閉選單"
        },

        // 8. Русский
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Разрешение: %dx%d (%.2f:1)  |  VFS: %s",
            "Совместимость с FusionFix",
            "Активен (Память)",
            "Авто (Язык игры)",

            "ЯЗЫК МОДА",
            "Язык интерфейса",
            "Выбирает язык меню мода. По умолчанию автоматически определяется установленный язык Splinter Cell: Blacklist.",
            "Определённый язык игры: %s",

            "ULTRAWIDE И КАМЕРА (FOV)",
            "Обнаружен FusionFix: проекция Ultrawide передана FusionFix.",
            "Включить поддержку Ultrawide и соотношения сторон",
            "Убирает чёрные полосы в 21:9/32:9, сохраняет меню паузы на весь экран и включает горизонтальный Hor+ FOV.",
            "Привязка HUD",
            "Задаёт расположение элементов HUD на широких экранах: по центру 16:9, по краям экрана или своя зона.",
            { "Режим 16:9 (HUD по центру)", "Режим 21:9 / Нативный (По краям)", "Пользовательский (Безопасная зона)" },
            "Безопасное соотношение HUD",
            "Ограничивает максимальную ширину угловых элементов HUD в пользовательском режиме привязки.",
            "Множитель FOV (Геймплей)",
            "Расширяет или сужает угол обзора, сохраняя плавные переходы в укрытии, приседе и прицеливании.",

            "СОВРЕМЕННЫЕ HD-ПРИЦЕЛЫ",
            "Стиль прицела",
            "Заменяет прицел 720p на чёткие заполненные HD-прицелы, меняющие цвет на красный (враг) и зелёный (союзник).",
            { "Минималистичный заполненный (HD)", "Круговой перекрестие (HD)", "Только центральная точка (HD)", "Оригинал (720p)" },
            "Масштаб прицела",
            "Регулирует размер как векторных HD-прицелов, так и стандартного прицела.",

            "ТОЧНОЕ МАСШТАБИРОВАНИЕ HUD",
            "Общий масштаб HUD",
            "Главный множитель масштаба для всех основных групп HUD (радар, гаджеты, патроны, цели и 3D-иконки).",
            "Радар / Миникарта",
            "Независимо изменяет размер радара и тактической миникарты.",
            "Гаджеты, оружие и боеприпасы",
            "Масштабирует панели оружия, гаджетов, счётчик патронов и индикатор «Отметить и устранить».",
            "Счётчик врагов и задачи",
            "Масштабирует список задач миссии, прогресс волн и панели счёта.",
            "3D-значки взаимодействия",
            "Масштабирует 3D-подсказки в мире: перебежки между укрытиями, взаимодействие, обнаружение и возрождение.",
            "Тексты, уведомления и меню",
            "Масштабирует обучение, диалоговые окна, уведомления, ленту управления и меню паузы.",

            "СУБТИТРЫ И 4K-КЭШ ШРИФТОВ",
            "Размер субтитров",
            "Независимо масштабирует субтитры, полностью сохраняя кириллицу, иероглифы и диакритические знаки.",
            "Вертикальный отступ",
            "Поднимает субтитры выше (отрицательные значения) или опускает ближе к нижнему краю (положительные).",
            "Сглаженный 4K-кэш шрифтов (Anti-Aliasing)",
            "Увеличивает кэш глифов Scaleform до 4K со сглаживанием краёв (для полного эффекта перезапустите игру).",

            "СОВРЕМЕННЫЕ ИКОНКИ ГЕЙМПАДА (HD)",
            "Стиль кнопок",
            "Мгновенно заменяет в VRAM значки Xbox 360 на HD-иконки Xbox Series X|S или PlayStation 5 DualSense.",
            { "Автоопределение", "Xbox Series X|S", "PlayStation 5 DualSense", "Оригинал (Xbox 360)" },
            "Обнаруженный геймпад: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Стандартный Xbox / XInput",

            "Сбросить",
            "Сохранить",
            "[HOME] Закрыть меню"
        },

        // 9. 日本語
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  解像度: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix 共存",
            "有効 (メモリ)",
            "自動 (ゲームの言語)",

            "MODの言語",
            "表示言語",
            "MODメニューの表示言語を選択します。初期設定ではインストールされたゲームの言語を自動検出します。",
            "検出されたゲーム言語: %s",

            "ウルトラワイド & カメラ (FOV)",
            "FusionFix を検出：ウルトラワイド投影は FusionFix に委譲されます。",
            "ネイティブ ウルトラワイド補正を有効化",
            "21:9/32:9 の黒帯を削除し、ポーズ画面も全画面に保ちつつ Hor+ 水平 FOV を適用します。",
            "HUD アンカー配置",
            "ウルトラワイド画面での HUD 配置を選択します（16:9 中央、画面両端、またはカスタム安全領域）。",
            { "16:9 モード (中央配置)", "21:9 / ネイティブ (画面両端)", "カスタム (水平安全領域)" },
            "カスタム HUD 安全比率",
            "カスタム配置選択時に画面端の HUD が使用する最大アスペクト比を設定します。",
            "ゲームプレイ FOV 倍率",
            "カバー、しゃがみ、エイム時の滑らかな補間を保ったまま視野角 (FOV) を調整します。",

            "HD モダンレティクル",
            "レティクル種別",
            "720p 照準を高精細な塗りつぶし HD ベクターレティクルに置換します（敵で赤、味方で緑に変化）。",
            { "ミニマル塗りつぶし (HD・色変化)", "円形クロスヘア (HD・色変化)", "センタードットのみ (HD・色変化)", "オリジナル (720p)" },
            "レティクル倍率",
            "カスタム HD レティクルとオリジナル照準のサイズを調整します。",

            "HUD 個別スケーリング",
            "HUD 全体スケール",
            "全 HUD 要素（レーダー、ガジェット、弾薬、目標、3D アイコン）に掛け合わされる基本倍率です。",
            "レーダー / ミニマップ",
            "戦術レーダーおよびミニマップの大きさを個別に調整します。",
            "ガジェット・武器・弾薬",
            "武器パネル、ガジェット数、弾薬表示、マーク＆エクスキュート表示を拡大・縮小します。",
            "敵数 & ミッション目標",
            "ミッション目標表示やウェーブ進行・スコアバーのサイズを調整します。",
            "3D ワールド操作アイコン",
            "カバー移動、インタラクト、発覚ゲージ、蘇生アイコンなど 3D 空間上の表示を調整します。",
            "テキスト・通知・メニュー",
            "チュートリアル通知、メッセージ枠、操作リボン、ポーズ画面の文字や UI を拡大・縮小します。",

            "字幕 & 4K フォントキャッシュ",
            "字幕サイズ",
            "日本語を含む全言語の文字・記号を崩さずに字幕サイズだけを個別に変更します。",
            "垂直位置 (余白)",
            "負の値で字幕を上に移動し、正の値で画面下端へ近づけます。",
            "アンチエイリアス対応 4K フォントキャッシュ",
            "Scaleform の文字キャッシュを滑らかな 4K 高精細表示へ拡張します（完全反映には再起動を推奨）。",

            "モダンコントローラーアイコン (HD)",
            "ボタンアイコン種別",
            "VRAM 上で Xbox 360 アイコンを Xbox Series X|S または PS5 DualSense の HD アイコンへ即時切替します。",
            { "自動検出", "Xbox Series X|S", "PlayStation 5 DualSense", "オリジナル (Xbox 360)" },
            "検出されたコントローラー: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "標準 Xbox / XInput",

            "初期設定に戻す",
            "今すぐ保存",
            "[HOME] 閉じる"
        },

        // 10. Polski
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Rozdzielczość: %dx%d (%.2f:1)  |  VFS: %s",
            "Współpraca z FusionFix",
            "Aktywny (Pamięć)",
            "Automatyczny (Język gry)",

            "JĘZYK MODA",
            "Język interfejsu",
            "Wybiera język menu moda. Domyślnie automatycznie dopasowuje się do języka gry Splinter Cell: Blacklist.",
            "Wykryty język gry: %s",

            "ULTRAWIDE I KAMERA (FOV)",
            "Wykryto FusionFix: projekcja Ultrawide przekazana do FusionFix.",
            "Włącz natywną obsługę Ultrawide",
            "Usuwa czarne pasy w 21:9/32:9, zachowuje pełny ekran w menu pauzy i stosuje poziome skalowanie FOV Hor+.",
            "Zakotwiczenie HUD",
            "Określa rozmieszczenie elementów HUD na szerokich ekranach: wyśrodkowane 16:9, krawędzie lub własna strefa.",
            { "Tryb 16:9 (HUD wyśrodkowany)", "Tryb 21:9 / Natywny (Krawędzie)", "Własny (Bezpieczna strefa)" },
            "Własna proporcja strefy HUD",
            "Ustawia maksymalną szerokość dla narożnych elementów HUD w trybie własnym.",
            "Mnożnik FOV (Rozgrywka)",
            "Poszerza lub zawęża pole widzenia (FOV) z zachowaniem płynnych przejść podczas krycia się, kucania i celowania.",

            "NOWOCZESNE CELOWNIKI HD",
            "Styl celownika",
            "Zastępuje celownik 720p ostrymi, wypełnionymi celownikami wektorowymi HD zmieniającymi kolor na wrogu i sojuszniku.",
            { "Minimalistyczny wypełniony (HD)", "Celownik kołowy z krzyżem (HD)", "Tylko centralna kropka (HD)", "Oryginalny (720p)" },
            "Skala celownika",
            "Reguluje rozmiar zarówno celowników wektorowych HD, jak i oryginalnego celownika.",

            "SZCZEGÓŁOWE SKALOWANIE HUD",
            "Ogólna skala HUD",
            "Główny mnożnik łączony z poszczególnymi sekcjami HUD (radar, gadżety, amunicja, cele i ikony 3D).",
            "Radar / Minimapa",
            "Niezależnie skaluje radar oraz taktyczną minimapę.",
            "Gadżety, broń i amunicja",
            "Skaluje panele broni, liczniki gadżetów, amunicję oraz wskaźnik Oznacz i Wykonaj.",
            "Liczba wrogów i cele",
            "Skaluje cele misji, postęp fal oraz paski wyników.",
            "Ikony interakcji 3D (Świat)",
            "Skaluje podpowiedzi w świecie 3D: zmiana osłony, interakcje, wykrycie i reanimacja.",
            "Teksty, powiadomienia i menu",
            "Skaluje samouczki, okna komunikatów, powiadomienia, paski sterowania i menu pauzy.",

            "NAPISY I PAMIĘĆ CZCIONEK 4K",
            "Rozmiar napisów",
            "Skaluje napisy dialogowe niezależnie, zachowując w 100% polskie znaki i alfabety wszystkich języków.",
            "Pozycja pionowa (Margines)",
            "Przesuwa napisy wyżej (wartości ujemne) lub bliżej dolnej krawędzi (wartości dodatnie).",
            "Wygładzony bufor czcionek 4K (Anti-Aliasing)",
            "Podnosi pamięć glifów Scaleform do 4K z wygładzaniem krawędzi (zalecany restart gry).",

            "NOWOCZESNE IKONY KONTROLERA (HD)",
            "Styl przycisków",
            "Podmienia w locie w pamięci VRAM ikony Xbox 360 na nowoczesne ikony HD Xbox Series X|S lub PS5 DualSense.",
            { "Autowykrywanie", "Xbox Series X|S", "PlayStation 5 DualSense", "Oryginalny (Xbox 360)" },
            "Wykryty kontroler: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standardowy Xbox / XInput",

            "Przywróć domyślne",
            "Zapisz teraz",
            "[HOME] Zamknij menu"
        },

        // 11. Dansk
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Opløsning: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix-sameksistens",
            "Aktiv (Hukommelse)",
            "Auto (Spillets sprog)",

            "MOD-SPROG",
            "Grænsefladesprog",
            "Vælger mod-menuens sprog. Som standard registreres det installerede sprog i Splinter Cell: Blacklist automatisk.",
            "Registreret spilsprog: %s",

            "ULTRAWIDE & KAMERA (FOV)",
            "FusionFix fundet: Ultrawide-projektion overlades til FusionFix.",
            "Aktiver indbygget Ultrawide-understøttelse",
            "Fjerner sorte bjælker i 21:9/32:9, bevarer pausemenuer i fuld skærm og anvender horisontal Hor+ FOV-skalering.",
            "HUD-forankring",
            "Styrer hvor HUD-elementer placeres på Ultrawide-skærme: 16:9 centreret, skærmkanter eller brugerdefineret.",
            { "16:9-tilstand (HUD centreret)", "21:9 / Indbygget (Skærmkanter)", "Brugerdefineret (Sikker zone)" },
            "Brugerdefineret HUD-billedformat",
            "Angiver den maksimale bredde for hjørneelementer i HUD'et ved brugerdefineret forankring.",
            "FOV-multiplikator (Gameplay)",
            "Justerer synsfeltet (FOV) med jævne overgange ved dækning, dukning og sigte.",

            "MODERNE HD-SIGTEKORN",
            "Sigtekornstil",
            "Erstatter 720p-sigtekornet med skarpe udfyldte HD-sigtekorn, der bliver røde på fjender og grønne på allierede.",
            { "Minimalistisk udfyldt (HD - Farveskift)", "Cirkel-sigtekors (HD - Farveskift)", "Kun centerprik (HD - Farveskift)", "Original (720p)" },
            "Sigtekorn-skala",
            "Justerer størrelsen på både HD-vektorsigtekorn og spillets originale sigtekorn.",

            "GRANULÆR HUD-SKALERING",
            "Global HUD-skala",
            "Hovedmultiplikator kombineret med alle HUD-grupper (radar, gadgets, ammunition, mål og 3D-ikoner).",
            "Radar / Minikort",
            "Skalerer den taktiske radar og minikortet uafhængigt.",
            "Gadgets, våben og ammunition",
            "Skalerer våbenpaneler, gadget-tællere, ammunition og Marker & Udfør-indikatorer.",
            "Fjendetæller og mål",
            "Skalerer missionsmål, bølgefremskridt og pointbjælker.",
            "3D-verden interaktionsikoner",
            "Skalerer 3D-prompts som dækningsskift, interaktioner, opdagelse og genoplivning.",
            "Tekster, notifikationer og menuer",
            "Skalerer vejledninger, dialogbokse, notifikationer, kontrolbånd og pausemenuer.",

            "UNDERTEKSTER & 4K-SKRIFTCACHE",
            "Undertekststørrelse",
            "Skalerer undertekster separat og bevarer alle specialtegn og bogstaver på tværs af alle sprog.",
            "Lodret position (Margen)",
            "Flytter undertekster højere op (negative værdier) eller tættere på bunden (positive værdier).",
            "Udjævnet 4K-skriftcache (Anti-Aliasing)",
            "Opgraderer Scaleform-glyfteksturer til jævn 4K anti-aliasing (genstart anbefales for fuld effekt).",

            "MODERNE CONTROLLER-IKONER (HD)",
            "Knapstil",
            "Skifter øjeblikkeligt knapikoner i VRAM mellem Xbox Series X|S, PlayStation 5 DualSense og original Xbox 360.",
            { "Auto-registrering", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Registreret controller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standard Xbox / XInput",

            "Nulstil",
            "Gem nu",
            "[HOME] Luk menu"
        },

        // 12. Nederlands
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Resolutie: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix-co-existentie",
            "Actief (Geheugen)",
            "Automatisch (Speltaal)",

            "MOD-TAAL",
            "Interfacetaal",
            "Kiest de taal van het mod-menu. Detecteert standaard automatisch de geïnstalleerde taal van Splinter Cell: Blacklist.",
            "Gedetecteerde speltaal: %s",

            "ULTRAWIDE & CAMERA (FOV)",
            "FusionFix gedetecteerd: Ultrawide-projectie wordt overgelaten aan FusionFix.",
            "Native Ultrawide & beeldverhouding inschakelen",
            "Verwijdert zwarte balken in 21:9/32:9, houdt pauzemenu's schermvullend en gebruikt horizontale Hor+ FOV-schaling.",
            "HUD-verankering",
            "Bepaalt waar de HUD wordt geplaatst op Ultrawide-schermen: 16:9 gecentreerd, schermranden of aangepaste zone.",
            { "16:9-modus (HUD gecentreerd)", "21:9 / Native (Schermranden)", "Aangepast (Horizontale veilige zone)" },
            "Aangepaste veilige HUD-verhouding",
            "Stelt de maximale breedteverhouding in voor HUD-elementen in de hoeken bij aangepaste verankering.",
            "FOV-vermenigvuldiger (Gameplay)",
            "Vergroot of verkleint het gezichtsveld (FOV) met vloeiende overgangen bij dekking, bukken en richten.",

            "MODERNE HD-VIZIEREN",
            "Vizierstijl",
            "Vervangt het 720p-vizier door scherpe gevulde HD-vizieren die rood kleuren op vijanden en groen op bondgenoten.",
            { "Minimalistisch gevuld (HD - Kleurwissel)", "Cirkel-dradenkruis (HD - Kleurwissel)", "Alleen middelpunt (HD - Kleurwissel)", "Origineel (720p)" },
            "Vizierschaal",
            "Past de grootte aan van zowel de HD-vectorvizieren als het originele vizier.",

            "GRANULAIRE HUD-SCHALING",
            "Algemene HUD-schaal",
            "Hoofdschaalfactor voor alle HUD-onderdelen samen (radar, gadgets, munitie, doelen en 3D-iconen).",
            "Radar / Minimap",
            "Schaalt de tactische radar en minimap onafhankelijk.",
            "Gadgets, wapens & munitie",
            "Schaalt wapenpanelen, gadgets, munitietellers en Mark & Execute-indicatoren.",
            "Vijandenteller & doelen",
            "Schaalt missiedoelen, golfvoortgang en scorebalken.",
            "3D-interactie-iconen (Wereld)",
            "Schaalt 3D-meldingen in de wereld zoals dekking, interacties, detectie en reanimatie.",
            "Teksten, meldingen & menu's",
            "Schaalt tutorials, dialoogvensters, meldingen, bedieningsbalken en pauzemenu's.",

            "ONDERTITELS & 4K-LETTERTYPECACHE",
            "Grootte van ondertitels",
            "Schaalt ondertitels afzonderlijk met volledig behoud van accenten en tekens in elke taal.",
            "Verticale positie (Marge)",
            "Verplaatst ondertitels omhoog (negatieve waarden) of dichter naar de onderrand (positieve waarden).",
            "Vloeiende 4K-lettertypecache (Anti-Aliasing)",
            "Verhoogt de Scaleform-glyfcache naar 4K met anti-aliasing (herstart aanbevolen voor volledig effect).",

            "MODERNE CONTROLLER-ICONEN (HD)",
            "Knopstijl",
            "Wisselt direct in VRAM de Xbox 360-knoppen om voor HD-iconen van Xbox Series X|S of PlayStation 5 DualSense.",
            { "Auto-detectie", "Xbox Series X|S", "PlayStation 5 DualSense", "Origineel (Xbox 360)" },
            "Gedetecteerde controller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standaard Xbox / XInput",

            "Standaardwaarden",
            "Nu opslaan",
            "[HOME] Menu sluiten"
        },

        // 13. Norsk
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Oppløsning: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix-sameksistens",
            "Aktiv (Minne)",
            "Auto (Spillspråk)",

            "MOD-SPRÅK",
            "Grensesnittspråk",
            "Velger språket for mod-menyen. Som standard oppdages språket i Splinter Cell: Blacklist automatisk.",
            "Oppdaget spillspråk: %s",

            "ULTRAWIDE & KAMERA (FOV)",
            "FusionFix oppdaget: Ultrawide-projeksjon håndteres av FusionFix.",
            "Aktiver innebygd Ultrawide-støtte",
            "Fjerner svarte kanter i 21:9/32:9, beholder pausemenyer i fullskjerm og gir horisontal Hor+ FOV-skalering.",
            "HUD-forankring",
            "Bestemmer hvor HUD plasseres på Ultrawide-skjermer: 16:9 sentrert, skjermkanter eller egendefinert sone.",
            { "16:9-modus (HUD sentrert)", "21:9 / Innebygd (Skjermkanter)", "Egendefinert (Horisontal sone)" },
            "Egendefinert sikker HUD-proporsjon",
            "Angir maksimal bredde for hjørneelementer i HUD når egendefinert forankring er valgt.",
            "FOV-multiplikator (Spill)",
            "Justerer synsfeltet (FOV) med myke overganger ved dekning, dukking og sikting.",

            "MODERNE HD-SIKTER",
            "Siktestil",
            "Erstatter 720p-siktet med skarpe fylte HD-sikter som skifter farge på fiender (rød) og allierte (grønn).",
            { "Minimalistisk fylt (HD - Fargeskift)", "Sirkel-trådkors (HD - Fargeskift)", "Kun senterpunkt (HD - Fargeskift)", "Original (720p)" },
            "Sikteskala",
            "Justerer størrelsen på både egne HD-vektorsikter og det originale siktet.",

            "GRANULÆR HUD-SKALERING",
            "Global HUD-skala",
            "Hovedmultiplikator som kombineres med alle HUD-grupper (radar, utstyr, ammunisjon, mål og 3D-ikoner).",
            "Radar / Minikart",
            "Skalerer den taktiske radaren og minikartet uavhengig.",
            "Utstyr, våpen og ammunisjon",
            "Skalerer våpenpaneler, utstyrstellere, ammunisjon og Marker og Utfør-indikatorer.",
            "Fiendeteller og mål",
            "Skalerer oppdragsmål, bølgeframdrift og poenglinjer.",
            "3D-verden interaksjonsikoner",
            "Skalerer 3D-varsler som dekningsbytte, interaksjoner, oppdagelse og gjenoppliving.",
            "Tekster, varsler og menyer",
            "Skalerer veiledninger, dialogbokser, varsler, kontrollbånd og pausemenyer.",

            "UNDERTEKSTER & 4K-SKRIFTCACHE",
            "Undertekststørrelse",
            "Skalerer undertekster separat og bevarer alle spesialtegn og alfabeter på tvers av alle språk.",
            "Vertikal posisjon (Marg)",
            "Flytter undertekstene høyere opp (negative verdier) eller nærmere bunnen (positive verdier).",
            "Utjevnet 4K-skriftcache (Anti-Aliasing)",
            "Øker Scaleform-tegnbufferet til 4K med kantutjevning (omstart anbefales for full effekt).",

            "MODERNE KONTROLLERIKONER (HD)",
            "Knappestil",
            "Bytter øyeblikkelig knappeikoner i VRAM mellom Xbox Series X|S, PlayStation 5 DualSense og original Xbox 360.",
            { "Auto-oppdag", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Oppdaget kontroller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standard Xbox / XInput",

            "Tilbakestill",
            "Lagre nå",
            "[HOME] Lukk meny"
        },

        // 14. Svenska
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Upplösning: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix-samexistens",
            "Aktiv (Minne)",
            "Auto (Spelets språk)",

            "MOD-SPRÅK",
            "Gränssnittsspråk",
            "Väljer språk för mod-menyn. Som standard identifieras ditt installerade språk i Splinter Cell: Blacklist automatiskt.",
            "Upptäckt spelspråk: %s",

            "ULTRAWIDE & KAMERA (FOV)",
            "FusionFix upptäckt: Ultrawide-projektion sköts av FusionFix.",
            "Aktivera inbyggt Ultrawide-stöd",
            "Tar bort svarta kanter i 21:9/32:9, håller pausmenyer i helskärm och ger horisontell Hor+ FOV-skalning.",
            "HUD-förankring",
            "Styr var HUD placeras på bredbildsskärmar: 16:9 centrerad, skärmkanter eller anpassad säker zon.",
            { "16:9-läge (HUD centrerad)", "21:9 / Inbyggt (Skärmkanter)", "Anpassad (Horisontell zon)" },
            "Anpassat HUD-bildförhållande",
            "Anger maximal bredd för HUD-element i hörnen när anpassad förankring används.",
            "FOV-multiplikator (Spel)",
            "Justerar synfältet (FOV) med mjuka övergångar vid skydd, hukning och siktning.",

            "MODERNA HD-SIKTEN",
            "Siktesstil",
            "Ersätter 720p-siktet med skarpa fyllda HD-sikten som blir röda på fiender och gröna på allierade.",
            { "Minimalistiskt fyllt (HD - Färgskifte)", "Cirkelhårkors (HD - Färgskifte)", "Endast mittpunkt (HD - Färgskifte)", "Original (720p)" },
            "Siktesskala",
            "Justerar storleken på både HD-vektorsikten och originalsiktet.",

            "GRANULÄR HUD-SKALNING",
            "Global HUD-skala",
            "Huvudmultiplikator som kombineras med alla HUD-grupper (radar, prylar, ammo, mål och 3D-ikoner).",
            "Radar / Minikarta",
            "Skalar den taktiska radarn och minikartan oberoende.",
            "Prylar, vapen & ammunition",
            "Skalar vapenpaneler, prylräknare, ammunitionsvisning och Markera & Utför-indikatorer.",
            "Fienderäknare & mål",
            "Skalar uppdragsmål, vågframsteg och poängfält.",
            "3D-värld interaktionsikoner",
            "Skalar 3D-ikoner i spelvärlden såsom skyddsförflyttning, interaktioner, upptäckt och återupplivning.",
            "Texter, aviseringar & menyer",
            "Skalar guider, dialogrutor, aviseringar, kontrollband och pausmenyer.",

            "UNDERTEXTER & 4K-TECKENCACHE",
            "Undertextstorlek",
            "Skalar undertexter separat och bevarar alla specialtecken och alfabet på alla språk.",
            "Vertikal position (Marginal)",
            "Flyttar undertexter högre upp (negativa värden) eller närmare nederkanten (positiva värden).",
            "Utjämnad 4K-teckencache (Anti-Aliasing)",
            "Höjer Scaleforms teckencache till 4K med kantutjämning (omstart rekommenderas för full effekt).",

            "MODERNA HANDKONTROLLIKONER (HD)",
            "Knappstil",
            "Byter direkt i VRAM mellan knappar för Xbox Series X|S, PlayStation 5 DualSense eller original Xbox 360.",
            { "Autodetektera", "Xbox Series X|S", "PlayStation 5 DualSense", "Original (Xbox 360)" },
            "Upptäckt handkontroll: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standard Xbox / XInput",

            "Återställ",
            "Spara nu",
            "[HOME] Stäng meny"
        },

        // 15. Magyar
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Felbontás: %dx%d (%.2f:1)  |  VFS: %s",
            "FusionFix együttműködés",
            "Aktív (Memória)",
            "Automatikus (Játék nyelve)",

            "MOD NYELVE",
            "Felület nyelve",
            "Kiválasztja a mod menüjének nyelvét. Alapértelmezés szerint automatikusan felismeri a Splinter Cell: Blacklist nyelvét.",
            "Felismert játéknyelv: %s",

            "ULTRAWIDE ÉS KAMERA (FOV)",
            "FusionFix észlelve: az Ultrawide vetítést a FusionFix kezeli.",
            "Natív Ultrawide és képarány támogatás",
            "Eltávolítja a fekete sávokat 21:9/32:9 módban, teljes képernyőn tartja a menüket és Hor+ vízszintes FOV-ot használ.",
            "HUD rögzítés",
            "Beállítja a HUD elhelyezését Ultrawide kijelzőkön: 16:9 középre igazítva, képernyő széleihez vagy egyéni zónába.",
            { "16:9 mód (HUD középen)", "21:9 / Natív (Képernyő szélei)", "Egyéni (Vízszintes biztonságos zóna)" },
            "Egyéni HUD képarány",
            "Meghatározza a szélső HUD elemek maximális szélességét egyéni rögzítési módban.",
            "FOV szorzó (Játékmenet)",
            "Módosítja a látómezőt (FOV), miközben megőrzi a sima átmenetet fedezéknél, guggolásnál és célzásnál.",

            "MODERN HD CÉLKERESZTEK",
            "Célkereszt stílusa",
            "Lecseréli a 720p célkeresztet éles, kitöltött HD célkeresztekre, amelyek ellenségen pirosra, szövetségesen zöldre váltanak.",
            { "Minimalista kitöltött (HD - Színváltós)", "Kör alakú célkereszt (HD - Színváltós)", "Csak középpont (HD - Színváltós)", "Eredeti (720p)" },
            "Célkereszt mérete",
            "Állítja mind a HD vektoros célkeresztek, mind az eredeti célkereszt méretét.",

            "RÉSZLETES HUD MÉRETEZÉS",
            "Általános HUD méret",
            "Fő méretszorzó, amely minden HUD csoporttal együtt érvényesül (radar, eszközök, lőszer, célok és 3D ikonok).",
            "Radar / Minitérkép",
            "Külön szabályozza a taktikai radar és a minitérkép méretét.",
            "Eszközök, fegyverek és lőszer",
            "Méretezi a fegyverpaneleket, kütyüszámlálókat, lőszerkijelzőt és a Jelölés és Kivégzés jelzőket.",
            "Ellenségek és küldetéscélok",
            "Méretezi a küldetési célokat, a hullámok előrehaladását és a pontozósávokat.",
            "3D világi interakciós ikonok",
            "Méretezi a 3D jelzéseket: fedezékváltás, interakciók, észlelésjelző és újraélesztés.",
            "Szövegek, értesítések és menük",
            "Méretezi az oktatóüzeneteket, párbeszédablakokat, értesítéseket, vezérlősávokat és a szünet menüt.",

            "FELIRATOK ÉS 4K BETŰTÁR",
            "Feliratok mérete",
            "Önállóan méretezi a feliratokat, 100%-ban megőrizve minden nyelv ékezeteit és karakterkészletét.",
            "Függőleges pozíció (Margó)",
            "A negatív értékek feljebb tolják a feliratot, a pozitívak közelebb viszik az alsó szélhez.",
            "Élsimított 4K betűtár (Anti-Aliasing)",
            "A Scaleform karaktertárat 4K-ra növeli élsimítással (a teljes hatáshoz indítsa újra a játékot).",

            "MODERN KONTROLLER IKONOK (HD)",
            "Gombstílus",
            "Azonnal cseréli a VRAM-ban az Xbox 360 ikonokat modern Xbox Series X|S vagy PlayStation 5 DualSense HD ikonokra.",
            { "Automatikus észlelés", "Xbox Series X|S", "PlayStation 5 DualSense", "Eredeti (Xbox 360)" },
            "Észlelt kontroller: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Szabványos Xbox / XInput",

            "Alaphelyzet",
            "Mentés most",
            "[HOME] Menü bezárása"
        },

        // 16. Čeština
        {
            "SPLINTER CELL: BLACKLIST  |  MODERN HUD [HOME]",
            "API: %s  |  Rozlišení: %dx%d (%.2f:1)  |  VFS: %s",
            "Koexistence s FusionFix",
            "Aktivní (Paměť)",
            "Automaticky (Jazyk hry)",

            "JAZYK MODU",
            "Jazyk rozhraní",
            "Nastaví jazyk nabídky modu. Ve výchozím nastavení automaticky detekuje jazyk hry Splinter Cell: Blacklist.",
            "Rozpoznaný jazyk hry: %s",

            "ULTRAWIDE A KAMERA (FOV)",
            "Zjištěn FusionFix: projekce Ultrawide je předána do FusionFix.",
            "Povolit nativní podporu Ultrawide",
            "Odstraní černé pruhy v 21:9/32:9, udrží menu pauzy na celou obrazovku a aktivuje horizontální Hor+ FOV.",
            "Ukotvení HUD",
            "Určuje umístění prvků HUD na širokoúhlých monitorech: vycentrované 16:9, okraje obrazovky nebo vlastní zóna.",
            { "Režim 16:9 (HUD na střed)", "Režim 21:9 / Nativní (Okraje)", "Vlastní (Horizontální zóna)" },
            "Vlastní bezpečný poměr HUD",
            "Určuje maximální šířku pro rohové prvky HUD při vlastním ukotvení.",
            "Násobitel FOV (Hratelnost)",
            "Upravuje zorné pole (FOV) při zachování plynulých přechodů v krytu, dřepu i při míření.",

            "MODERNÍ HD ZAMĚŘOVAČE",
            "Styl zaměřovače",
            "Nahradí 720p zaměřovač ostrými vyplněnými HD zaměřovači, které zčervenají na nepřátelích a zezelenají na spojencích.",
            { "Minimalistický vyplněný (HD)", "Kruhový kříž (HD - změna barvy)", "Pouze středový bod (HD)", "Originální (720p)" },
            "Měřítko zaměřovače",
            "Mění velikost jak vlastních vektorových HD zaměřovačů, tak původního zaměřovače.",

            "PODROBNÉ MĚŘÍTKO HUD",
            "Globální měřítko HUD",
            "Hlavní násobitel kombinovaný s jednotlivými skupinami HUD (radar, pomůcky, munice, cíle a 3D ikony).",
            "Radar / Minimapa",
            "Nezávisle mění velikost taktického radaru a minimapy.",
            "Pomůcky, zbraně a munice",
            "Upravuje velikost panelů zbraní, počítadel pomůcek, munice a ukazatele Označit a popravit.",
            "Nepřátelé a cíle mise",
            "Mění velikost cílů mise, postupu vln a ukazatelů skóre.",
            "3D ikony interakcí (Svět)",
            "Mění velikost 3D značek ve světě: přechod mezi kryty, interakce, detekce a oživení.",
            "Texty, oznámení a menu",
            "Mění velikost výuky, dialogových oken, oznámení, lišt ovládání a menu pauzy.",

            "TITULKY A 4K MEZIPAMĚŤ PÍSEM",
            "Velikost titulků",
            "Mění velikost titulků samostatně se zachováním 100 % diakritiky a znaků všech jazyků.",
            "Svislá pozice (Okraj)",
            "Posune titulky výše (záporné hodnoty) nebo blíže ke spodnímu okraji (kladné hodnoty).",
            "Vyhlazená 4K mezipaměť písem (Anti-Aliasing)",
            "Zvyšuje mezipaměť glyfů Scaleform na 4K s vyhlazením hran (pro plný účinek hru restartujte).",

            "MODERNÍ IKONY OVLADAČE (HD)",
            "Styl tlačítek",
            "Okamžitě vymění ve VRAM ikony Xbox 360 za HD ikony Xbox Series X|S nebo PlayStation 5 DualSense.",
            { "Autodetekce", "Xbox Series X|S", "PlayStation 5 DualSense", "Originální (Xbox 360)" },
            "Zjištěný ovladač: %s",
            "PlayStation DualSense / DualShock (VID 054C)",
            "Standardní Xbox / XInput",

            "Obnovit výchozí",
            "Uložit nyní",
            "[HOME] Zavřít menu"
        }
    }};
}

namespace Localization
{
    void Init()
    {
        std::call_once(g_DetectOnce, []()
        {
            ModLanguage lang = ModLanguage::EN;
            std::string tok;
            if (ReadRegistryGameLanguage(lang, tok))
            {
                g_DetectedLanguage = lang;
                Logger::Log("Localization: Detected game language via Registry ('%s') -> %s",
                            tok.c_str(), GetLanguageDisplayName(g_DetectedLanguage));
                return;
            }
            if (ReadSteamManifestLanguage(lang, tok))
            {
                g_DetectedLanguage = lang;
                Logger::Log("Localization: Detected game language via Steam ACF ('%s') -> %s",
                            tok.c_str(), GetLanguageDisplayName(g_DetectedLanguage));
                return;
            }
            g_DetectedLanguage = MapWindowsUILanguage();
            Logger::Log("Localization: Fallback to Windows UI language -> %s",
                        GetLanguageDisplayName(g_DetectedLanguage));
        });
    }

    ModLanguage GetDetectedGameLanguage()
    {
        Init();
        return g_DetectedLanguage;
    }

    ModLanguage GetEffectiveLanguage()
    {
        Init();
        int mode = Config::Get().languageMode;
        if (mode >= 1 && mode <= 16)
            return static_cast<ModLanguage>(mode);
        return g_DetectedLanguage;
    }

    const UiStrings& GetStrings()
    {
        int idx = static_cast<int>(GetEffectiveLanguage()) - 1;
        if (idx < 0 || idx >= static_cast<int>(kAllStrings.size()))
            idx = 1; // English fallback
        return kAllStrings[idx];
    }

    const char* GetLanguageDisplayName(ModLanguage lang)
    {
        int idx = static_cast<int>(lang) - 1;
        if (idx < 0 || idx >= static_cast<int>(kNativeLangNames.size()))
            return "English";
        return kNativeLangNames[idx];
    }

    void BuildLanguageComboItems(const UiStrings& s, std::array<const char*, 17>& outItems)
    {
        outItems[0] = s.autoOptionLabel;
        for (size_t i = 0; i < kNativeLangNames.size(); ++i)
            outItems[i + 1] = kNativeLangNames[i];
    }

    std::string CollectAllGlyphs()
    {
        std::string all;
        all.reserve(65536);
        auto addStr = [&](const char* p)
        {
            if (p)
            {
                all.append(p);
                all.push_back(' ');
            }
        };

        for (const char* n : kNativeLangNames)
            addStr(n);

        for (const auto& s : kAllStrings)
        {
            addStr(s.windowTitle);
            addStr(s.statusLineFmt);
            addStr(s.vfsFusionFix);
            addStr(s.vfsMemory);
            addStr(s.autoOptionLabel);
            addStr(s.secLanguage);
            addStr(s.lblLanguageMode);
            addStr(s.descLanguageMode);
            addStr(s.lblDetectedLanguage);
            addStr(s.secUltrawide);
            addStr(s.msgFusionFixActive);
            addStr(s.chkUltrawide);
            addStr(s.descUltrawide);
            addStr(s.lblHudAnchoring);
            addStr(s.descHudAnchoring);
            for (const char* m : s.uwModes) addStr(m);
            addStr(s.lblCustomAspect);
            addStr(s.descCustomAspect);
            addStr(s.lblFovMultiplier);
            addStr(s.descFovMultiplier);
            addStr(s.secReticle);
            addStr(s.lblReticleStyle);
            addStr(s.descReticleStyle);
            for (const char* m : s.reticleStyles) addStr(m);
            addStr(s.lblReticleScale);
            addStr(s.descReticleScale);
            addStr(s.secHudScale);
            addStr(s.lblGlobalHudScale);
            addStr(s.descGlobalHudScale);
            addStr(s.lblRadarScale);
            addStr(s.descRadarScale);
            addStr(s.lblGadgetsAmmoScale);
            addStr(s.descGadgetsAmmoScale);
            addStr(s.lblHostilesObjectivesScale);
            addStr(s.descHostilesObjectivesScale);
            addStr(s.lblWorldIconsScale);
            addStr(s.descWorldIconsScale);
            addStr(s.lblMenusTextScale);
            addStr(s.descMenusTextScale);
            addStr(s.secSubtitles);
            addStr(s.lblSubtitleScale);
            addStr(s.descSubtitleScale);
            addStr(s.lblSubtitleOffset);
            addStr(s.descSubtitleOffset);
            addStr(s.chkHdVectorFontCache);
            addStr(s.descHdVectorFontCache);
            addStr(s.secController);
            addStr(s.lblControllerMode);
            addStr(s.descControllerMode);
            for (const char* m : s.ctrlModes) addStr(m);
            addStr(s.lblDetectedController);
            addStr(s.detectedPlayStation);
            addStr(s.detectedXbox);
            addStr(s.btnReset);
            addStr(s.btnSave);
            addStr(s.hintCloseMenu);
        }
        return all;
    }
}
