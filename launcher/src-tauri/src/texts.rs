//! The game's sentences that name a control, as they are for the headset's controllers and for what
//! the hands do in the full VR mode ("press B to drop the magazine, take a new one from your hip"):
//! hints and the tutorial's lessons, in every language of the game.
//!
//! The game keeps its texts in one `.locres` file a language: a list of keys, by namespace, each with
//! the number of its string, and after it the strings. The player's own file is read from the game
//! pak, the new sentences are added after the game's strings and their keys pointed at them; nothing
//! else in the file changes. A sentence is either ours (`assets/control-texts.tsv`: what the hands do)
//! or the game's own with only the button's name changed (`assets/control-buttons.tsv`: what the
//! button is called there, and the action).
//!
//! With the classic controls nothing is done by hand: the game's own sentences stand in place of ours
//! too, with the button's name changed (`assets/control-buttons-classic.tsv`).

use crate::pak;
use std::collections::HashMap;
use std::fs::File;
use std::path::Path;

/// `<language>\t<namespace>\t<key>\t<sentence>`; under the namespace "name", what an input is called.
const TEXTS: &str = include_str!("../assets/control-texts.tsv");
/// `<language>\t<namespace>\t<key>\t<the button's name in the game's sentence>\t<what takes its
/// place>`, in the order they stand there; `*\t<namespace>\t<key>\t=\t<key>` says another's sentence.
const BUTTONS: &str = include_str!("../assets/control-buttons.tsv");
/// The same for the sentences of `TEXTS`, with the classic controls.
const CLASSIC: &str = include_str!("../assets/control-buttons-classic.tsv");
const MAGIC: [u8; 16] = [0x0e, 0x14, 0x74, 0x75, 0x67, 0x4a, 0x03, 0xfc, 0x4a, 0x15, 0x90, 0x9d, 0xc3, 0x37, 0x7f, 0x1b];
const COMPACT: u8 = 1;

fn i32_at(d: &[u8], at: usize) -> Option<i32> {
    Some(i32::from_le_bytes(d.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

/// The string at `at` and where it ends: its length in characters, less than 0 for UTF-16.
fn string_at(d: &[u8], at: usize) -> Option<(String, usize)> {
    let n = i32_at(d, at)?;
    let from = at + 4;
    if n >= 0 {
        let end = from.checked_add(n as usize)?;
        let bytes = d.get(from..end)?;
        Some((String::from_utf8_lossy(bytes.strip_suffix(&[0]).unwrap_or(bytes)).into_owned(), end))
    } else {
        let end = from.checked_add(n.unsigned_abs() as usize * 2)?;
        let units: Vec<u16> = d.get(from..end)?.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        Some((String::from_utf16_lossy(units.strip_suffix(&[0]).unwrap_or(&units)), end))
    }
}

fn utf16(text: &str) -> Vec<u8> {
    let units: Vec<u16> = text.encode_utf16().chain([0]).collect();
    let mut out = (-(units.len() as i32)).to_le_bytes().to_vec();
    out.extend(units.iter().flat_map(|u| u.to_le_bytes()));
    out
}

/// A file read: its strings, where they begin, and for every key where the number of its string is
/// written and that number.
struct Texts {
    strings: Vec<String>,
    at: usize,
    keys: HashMap<(String, String), (usize, usize)>,
}

/// `None` when the file is not of the form known, to its very end.
fn read(locres: &[u8]) -> Option<Texts> {
    if locres.get(..16)? != MAGIC || *locres.get(16)? != COMPACT {
        return None;
    }
    let start = usize::try_from(i64::from_le_bytes(locres.get(17..25)?.try_into().ok()?)).ok()?;
    let mut strings = Vec::new();
    let mut end = start.checked_add(4)?;
    for _ in 0..i32_at(locres, start)? {
        let (text, after) = string_at(locres, end)?;
        strings.push(text);
        end = after;
    }
    let mut keys = HashMap::new();
    let mut at = 29;
    for _ in 0..i32_at(locres, 25)? {
        let (namespace, after) = string_at(locres, at)?;
        at = after + 4;
        for _ in 0..i32_at(locres, after)? {
            let (key, after) = string_at(locres, at)?;
            // (The hash of the source text, by which the game tells that a translation is its own.)
            let index = after + 4;
            let number = usize::try_from(i32_at(locres, index)?).ok()?;
            if number >= strings.len() {
                return None;
            }
            keys.insert((namespace.clone(), key), (index, number));
            at = index + 4;
        }
    }
    // The strings follow the keys and end with the file, for more to follow them.
    (at == start && end == locres.len()).then_some(Texts { strings, at: start, keys })
}

/// `locres` with `sentences` (namespace, key) in place of the game's. A key the file does not have is
/// left out; `None` when it has none of them.
fn with_sentences(locres: &[u8], texts: &Texts, sentences: &HashMap<(&str, &str), String>) -> Option<Vec<u8>> {
    let mut out = locres.to_vec();
    let mut added = Vec::new();
    let mut places: Vec<_> = sentences.iter().filter_map(|((n, k), text)| Some((texts.keys.get(&(n.to_string(), k.to_string()))?.0, text))).collect();
    places.sort_unstable();
    for (index, text) in places {
        let new = i32::try_from(texts.strings.len() + added.len()).ok()?;
        out[index..index + 4].copy_from_slice(&new.to_le_bytes());
        added.push(utf16(text));
    }
    if added.is_empty() {
        return None;
    }
    out[texts.at..texts.at + 4].copy_from_slice(&i32::try_from(texts.strings.len() + added.len()).ok()?.to_le_bytes());
    out.extend(added.concat());
    Some(out)
}

/// Whether `spec` is that of the full VR mode, where the hands do what the classic controls have a
/// button for: there the turning stick alone gives the directional buttons.
pub fn by_hand(spec: &str) -> bool {
    spec.split([',', ';']).any(|b| b.starts_with("dpad="))
}

/// What a sentence calls an action's control: a letter, or the input's name in the language, with the
/// way a stick is pushed. `spec` is that of the icons (`Settings::icons_spec`).
fn control(action: &str, spec: &str, names: &HashMap<&str, &str>) -> Option<String> {
    let (bindings, shift) = spec.split_once(';').unwrap_or((spec, ""));
    let bound = |button: &str| bindings.split(',').find_map(|b| b.split_once('=').filter(|(k, _)| *k == button).map(|(_, input)| input));
    if !by_hand(spec) {
        // The directional buttons are the right stick with an input held.
        let way = match action {
            "Cameras" | "Attachments" => "",
            "NearestFriendlyDeathCam" => "up",
            "NextObjectiveDeathCam" => "down",
            _ => "-",
        };
        if way != "-" {
            let stick = input_name(&format!("rstick{way}"), names)?;
            return Some(if shift == "rstick" { stick } else { format!("{} + {stick}", input_name(shift, names)?) });
        }
    }
    let input = match action {
        "Melee" | "Turn" => bound("r3")?.to_string(),
        "Move" | "Sprint" => bound("l3")?.to_string(),
        "Cameras" => bound("dpad")?.to_string(),
        "NearestFriendlyDeathCam" | "Attachments" => format!("{}up", bound("dpad")?),
        "NextObjectiveDeathCam" => bound("dpaddown")?.to_string(),
        "Crouch" | "ExitDeathCam" => bound("circle")?.to_string(),
        "Interact" => bound("interact").or_else(|| bound("cross"))?.to_string(),
        "Pause" => bound("options")?.to_string(),
        "CycleWristTablet" => bound("r1")?.to_string(),
        "ReloadWeapon" => bound("square")?.to_string(),
        "NextWeapon" => bound("triangle")?.to_string(),
        "RightHandAction1" => bound("r2")?.to_string(),
        "UsePrimaryEquipment" => bound("l1")?.to_string(),
        "UseSecondaryEquipment" => bound("l2")?.to_string(),
        _ => return None,
    };
    input_name(&input, names)
}

/// A letter, or the input's name in the language, with the way a stick is pushed.
fn input_name(input: &str, names: &HashMap<&str, &str>) -> Option<String> {
    if input.len() == 1 {
        return Some(input.to_uppercase());
    }
    if input == "menu" {
        return Some(names.get("Menu")?.to_string());
    }
    let (side, part) = match input.split_at(1) {
        ("l", part) => ("Left", part),
        ("r", part) => ("Right", part),
        _ => return None,
    };
    let (part, way) = ["up", "down"].iter().find_map(|w| part.strip_suffix(w).map(|p| (p, *w))).unwrap_or((part, ""));
    let capital = |s: &str| s[..1].to_uppercase() + &s[1..];
    let name = names.get(format!("{side}{}", capital(part)).as_str())?;
    Some(if way.is_empty() { name.to_string() } else { format!("{name} {}", names.get(capital(way).as_str())?) })
}

fn names(language: &str) -> HashMap<&'static str, &'static str> {
    TEXTS.lines().filter_map(|l| l.strip_prefix(language)?.strip_prefix("\tname\t")?.split_once('\t')).collect()
}

/// `text` with the controls of its `{actions}` named; `None` when one has no name.
fn named(text: &str, spec: &str, names: &HashMap<&str, &str>) -> Option<String> {
    let mut out = String::new();
    let mut rest = text;
    while let Some((before, after)) = rest.split_once('{') {
        let (action, after) = after.split_once('}')?;
        out += before;
        out += &control(action, spec, names)?;
        rest = after;
    }
    Some(out + rest)
}

/// Our sentences in `language`; one with a control that cannot be named is left as the game has it.
fn sentences(language: &str, spec: &str) -> HashMap<(&'static str, &'static str), String> {
    let names = names(language);
    TEXTS
        .lines()
        .filter_map(|line| {
            let mut fields = line.splitn(4, '\t');
            let (l, namespace, key, text) = (fields.next()?, fields.next()?, fields.next()?, fields.next()?);
            let ours = l == language && namespace != "name";
            ours.then(|| Some(((namespace, key), named(text, spec, &names)?.replace("\\n", "\n")))).flatten()
        })
        .collect()
}

/// The game's own sentences with the buttons called what they are here. One that does not read as
/// expected stays as it is, and its key goes to `left`.
fn renamed(texts: &Texts, language: &str, spec: &str, left: &mut Vec<String>) -> HashMap<(&'static str, &'static str), String> {
    let names = names(language);
    let mut done: HashMap<(&str, &str), Option<(String, String)>> = HashMap::new(); // what is behind, what is ahead
    let mut again = Vec::new();
    for line in BUTTONS.lines().chain(if by_hand(spec) { "" } else { CLASSIC }.lines()) {
        let fields: Vec<&str> = line.split('\t').collect();
        let &[l, namespace, key, button, instead] = fields.as_slice() else { continue };
        if l == "*" {
            again.push((namespace, key, instead));
        }
        if l != language {
            continue;
        }
        let so_far = done.entry((namespace, key)).or_insert_with(|| {
            let (_, number) = *texts.keys.get(&(namespace.to_string(), key.to_string()))?;
            Some((String::new(), texts.strings[number].clone()))
        });
        *so_far = so_far.take().and_then(|(behind, ahead)| {
            let (before, after) = ahead.split_once(button.replace("\\r", "\r").replace("\\n", "\n").as_str())?;
            Some((behind + before + &named(instead, spec, &names)?, after.to_string()))
        });
    }
    let mut out = HashMap::new();
    for ((namespace, key), text) in done {
        match text {
            Some((behind, ahead)) => drop(out.insert((namespace, key), behind + &ahead)),
            None => left.push(format!("{language} {key}")),
        }
    }
    for (namespace, key, other) in again {
        if let Some(text) = out.get(&(namespace, other)).cloned() {
            out.insert((namespace, key), text);
        }
    }
    left.sort();
    out
}

/// The text files the mod pak gets: one for each language of the game that we have sentences in.
/// `left`: the sentences of the game that are not as expected and stay as they are.
pub fn files(game_pak: &Path, spec: &str, left: &mut Vec<String>) -> Result<Vec<(String, Vec<u8>)>, String> {
    let mut f = File::open(game_pak).map_err(|e| format!("{}: {e}", game_pak.display()))?;
    let mut out = Vec::new();
    for entry in pak::read_index(&mut f)? {
        let lower = entry.name.to_ascii_lowercase();
        let Some(language) = lower.strip_prefix("firewall/content/localization/game/").and_then(|n| n.strip_suffix("/game.locres")) else { continue };
        let Some(language) = TEXTS.lines().filter_map(|l| l.split('\t').next()).find(|l| l.eq_ignore_ascii_case(language)) else { continue };
        let Ok(locres) = pak::entry_data(&mut f, &entry) else { continue };
        let Some(texts) = read(&locres) else {
            left.push(format!("{language}, the whole file"));
            continue;
        };
        let mut all = renamed(&texts, language, spec, left);
        if by_hand(spec) {
            all.extend(sentences(language, spec));
        }
        if let Some(changed) = with_sentences(&locres, &texts, &all) {
            out.push((entry.name.clone(), changed));
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::settings::Settings;

    fn latin(text: &str) -> Vec<u8> {
        let mut out = (text.len() as i32 + 1).to_le_bytes().to_vec();
        out.extend_from_slice(text.as_bytes());
        out.push(0);
        out
    }

    /// Two namespaces; two keys share a string, as the game's files have them.
    fn locres() -> Vec<u8> {
        let mut d = MAGIC.to_vec();
        d.push(COMPACT);
        d.extend_from_slice(&0i64.to_le_bytes());
        d.extend_from_slice(&2i32.to_le_bytes());
        for (namespace, keys) in [("Hints", vec![("HINTS_1", 0i32), ("HINTS_2", 1)]), ("Tutorial", vec![("TUTORIAL_1", 1)])] {
            d.extend(latin(namespace));
            d.extend_from_slice(&(keys.len() as i32).to_le_bytes());
            for (key, index) in keys {
                d.extend(latin(key));
                d.extend_from_slice(&0xdead_beefu32.to_le_bytes());
                d.extend_from_slice(&index.to_le_bytes());
            }
        }
        let strings = d.len() as i64;
        d[17..25].copy_from_slice(&strings.to_le_bytes());
        d.extend_from_slice(&2i32.to_le_bytes());
        d.extend(latin("Reload with Square."));
        d.extend(utf16("Più veloce"));
        d
    }

    /// Every sentence of a file, as the game would find it.
    fn all_of(d: &[u8]) -> HashMap<(String, String), String> {
        let strings = i64::from_le_bytes(d[17..25].try_into().unwrap()) as usize;
        let (mut texts, mut at) = (Vec::new(), strings + 4);
        for _ in 0..i32_at(d, strings).unwrap() {
            let (text, after) = string_at(d, at).unwrap();
            texts.push(text);
            at = after;
        }
        assert_eq!(at, d.len());
        let mut out = HashMap::new();
        at = 29;
        for _ in 0..i32_at(d, 25).unwrap() {
            let (namespace, after) = string_at(d, at).unwrap();
            at = after + 4;
            for _ in 0..i32_at(d, after).unwrap() {
                let (key, after) = string_at(d, at).unwrap();
                out.insert((namespace.clone(), key), texts[i32_at(d, after + 4).unwrap() as usize].clone());
                at = after + 8;
            }
        }
        out
    }

    fn with(d: &[u8], ours: &HashMap<(&str, &str), String>) -> Option<Vec<u8>> {
        with_sentences(d, &read(d)?, ours)
    }

    #[test]
    fn only_the_sentence_named_changes() {
        let ours = HashMap::from([(("Hints", "HINTS_2"), "Prendi la pistola\ndal fianco: è lì".to_string()), (("Hints", "HINTS_9"), "none".to_string())]);
        let changed = all_of(&with(&locres(), &ours).unwrap());
        let of = |n: &str, k: &str| changed[&(n.to_string(), k.to_string())].as_str();
        assert_eq!(of("Hints", "HINTS_2"), "Prendi la pistola\ndal fianco: è lì");
        // The other key of the same string keeps it.
        assert_eq!((of("Tutorial", "TUTORIAL_1"), of("Hints", "HINTS_1")), ("Più veloce", "Reload with Square."));
        assert_eq!(changed.len(), 3);
    }

    #[test]
    fn a_file_of_another_form_is_left_alone() {
        let ours = HashMap::from([(("Hints", "HINTS_2"), "x".to_string())]);
        let good = locres();
        assert!(with(&good, &HashMap::new()).is_none());
        for cut in [0, 10, 24, 40, good.len() - 1] {
            assert!(with(&good[..cut], &ours).is_none(), "{cut}");
        }
        let mut other = good.clone();
        other[16] = 3;
        assert!(with(&other, &ours).is_none());
        let mut longer = good;
        longer.push(0);
        assert!(with(&longer, &ours).is_none());
    }

    #[test]
    fn every_sentence_names_its_controls_in_every_language() {
        let languages: std::collections::BTreeSet<&str> = TEXTS.lines().filter_map(|l| l.split('\t').next()).collect();
        assert_eq!(languages.len(), 14);
        for hand in ["right", "left"] {
            for stick in ["left", "right"] {
                let spec = Settings { gun_hand: hand.into(), walk_stick: stick.into(), ..Settings::default() }.icons_spec();
                for language in &languages {
                    let all = sentences(language, &spec);
                    let lines = TEXTS.lines().filter(|l| l.starts_with(&format!("{language}\t")) && l.split('\t').nth(1) != Some("name")).count();
                    assert_eq!(all.len(), lines, "{language} {spec}");
                    assert!(all.values().all(|t| !t.contains(['{', '}'])));
                    let buttons: Vec<Vec<&str>> = BUTTONS.lines().map(|l| l.split('\t').collect()).filter(|f: &Vec<&str>| f[0] == *language).collect();
                    assert!(buttons.len() > 25, "{language}");
                    for f in buttons {
                        assert!(f.len() == 5 && !f[3].is_empty() && named(f[4], &spec, &names(language)).is_some(), "{f:?}");
                    }
                }
            }
        }
        let of = |hand: &str, key: &'static str| {
            let spec = Settings { gun_hand: hand.into(), ..Settings::default() }.icons_spec();
            sentences("en", &spec)[&(if key.starts_with('H') { "Hints" } else { "Tutorial" }, key)].clone()
        };
        assert!(of("right", "TUTORIAL_031").starts_with("Press B to drop the magazine, take a new one from your hip"));
        assert!(of("left", "TUTORIAL_031").starts_with("Press Y to drop the magazine"));
        assert_eq!(of("right", "HINTS_112"), "You can cancel a grenade throw by putting the grenade back on your chest.");
        assert!(of("right", "HINTS_061").contains("the pistol from your hip"));
    }

    #[test]
    fn the_classic_controls_keep_the_games_sentences_with_the_buttons_they_have() {
        let classic = Settings { full_vr_controls: false, ..Settings::default() };
        let spec = classic.icons_spec();
        assert!(!by_hand(&spec) && by_hand(&Settings::default().icons_spec()));
        let en = names("en");
        let of = |action: &str, spec: &str| control(action, spec, &en).unwrap_or_default();
        assert_eq!((of("ReloadWeapon", &spec).as_str(), of("Interact", &spec).as_str(), of("Crouch", &spec).as_str()), ("B", "A", "X"));
        assert_eq!(of("UsePrimaryEquipment", &spec), "LEFT GRIP");
        assert_eq!(of("Attachments", &spec), "RIGHT GRIP + RIGHT STICK");
        assert_eq!(of("NearestFriendlyDeathCam", &spec), "RIGHT GRIP + RIGHT STICK UP");
        assert_eq!(of("Pause", &spec), "MENU");
        let changed = Settings { bind_square: "ltrigger".into(), bind_cross: "none".into(), dpad_shift: "rstick".into(), ..classic }.icons_spec();
        assert_eq!((of("ReloadWeapon", &changed).as_str(), of("Attachments", &changed).as_str()), ("LEFT TRIGGER", "RIGHT STICK"));
        // What is bound to nothing has no name: the sentence stays as the game has it.
        assert_eq!(of("Interact", &changed), "");
        // Every sentence of ours but one (it told of something else) has its button in every language.
        let languages: std::collections::BTreeSet<&str> = TEXTS.lines().filter_map(|l| l.split('\t').next()).collect();
        for language in languages {
            let keys = |table: &str| -> std::collections::BTreeSet<String> {
                table.lines().filter(|l| l.starts_with(&format!("{language}\t")) && !l.contains("\tname\t")).filter_map(|l| Some(l.split('\t').nth(2)?.to_string())).collect()
            };
            let missing: Vec<String> = keys(TEXTS).difference(&keys(CLASSIC)).cloned().collect();
            assert_eq!(missing, ["HINTS_147"], "{language}");
            for l in CLASSIC.lines().chain(BUTTONS.lines()).filter(|l| l.starts_with(&format!("{language}\t"))) {
                assert!(named(l.split('\t').nth(4).unwrap(), &spec, &names(language)).is_some(), "{l}");
            }
        }
        let texts = Texts {
            strings: vec!["Press square to reload.".into()],
            at: 0,
            keys: HashMap::from([(("Tutorial".to_string(), "TUTORIAL_031".to_string()), (0, 0))]),
        };
        assert_eq!(renamed(&texts, "en", &spec, &mut Vec::new())[&("Tutorial", "TUTORIAL_031")], "Press B to reload.");
    }

    #[test]
    fn the_games_sentence_stays_but_for_the_button() {
        let made = |sentences: &[(&str, &str)]| Texts {
            strings: sentences.iter().map(|(_, t)| t.to_string()).collect(),
            at: 0,
            keys: sentences.iter().enumerate().map(|(i, (k, _))| (("Hints".to_string(), k.to_string()), (0, i))).collect(),
        };
        let mut left = Vec::new();
        // One with a button, one with two, one that calls it otherwise.
        let texts = made(&[("HINTS_098", "(the Circle button)"), ("HINTS_101", "L3? the Left Stick, L3!"), ("HINTS_103", "a wheel")]);
        let out = renamed(&texts, "en", &Settings::default().icons_spec(), &mut left);
        assert_eq!(out[&("Hints", "HINTS_098")], "(RIGHT STICK DOWN)");
        assert_eq!(out[&("Hints", "HINTS_053")], "(RIGHT STICK DOWN)"); // says the other again
        assert_eq!(out[&("Hints", "HINTS_101")], "L3? LEFT STICK, LEFT STICK!");
        assert!(!out.contains_key(&("Hints", "HINTS_103")) && !out.contains_key(&("Hints", "HINTS_089")));
        assert!(left.contains(&"en HINTS_103".to_string()) && !left.contains(&"en HINTS_098".to_string()));
    }

    /// Every text file of a real dump, read and changed: set FZH_MOD_GAME_PAK, then
    /// `cargo test --lib live_texts -- --ignored`
    #[test]
    #[ignore]
    fn live_texts() {
        let game_pak = std::path::PathBuf::from(std::env::var("FZH_MOD_GAME_PAK").expect("set FZH_MOD_GAME_PAK"));
        let mut left = Vec::new();
        // FZH_MOD_CLASSIC=1: with the classic controls.
        let settings = Settings { full_vr_controls: std::env::var_os("FZH_MOD_CLASSIC").is_none(), ..Settings::default() };
        let files = files(&game_pak, &settings.icons_spec(), &mut left).unwrap();
        assert_eq!((files.len(), left), (14, Vec::new()));
        let mut f = File::open(&game_pak).unwrap();
        let index = pak::read_index(&mut f).unwrap();
        for (name, changed) in &files {
            let before = all_of(&pak::entry_data(&mut f, index.iter().find(|e| e.name == *name).unwrap()).unwrap());
            let after = all_of(changed);
            assert_eq!(before.len(), after.len());
            if let Ok(folder) = std::env::var("FZH_TEXTS_OUT") {
                let mut lines: Vec<String> = after.iter().map(|((n, k), v)| format!("{n}\t{k}\t{v:?}\n")).collect();
                lines.sort();
                std::fs::write(Path::new(&folder).join(name.replace('/', "_")), lines.concat()).unwrap();
            }
            let changes = before.iter().filter(|(k, v)| after[*k] != **v).count();
            println!("{name}: {changes} of {} sentences", before.len());
            assert!(changes > 30 && changes < 70);
        }
    }
}
