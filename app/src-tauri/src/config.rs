use serde::{Deserialize, Serialize};
use specta::Type;

/// Bump on incompatible config.yaml changes. Keep in sync with
/// CURRENT_SCHEMA_VERSION in auth/core/auth_config.h.
pub const CURRENT_SCHEMA_VERSION: u32 = 2;

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct BiopassConfig {
    pub schema_version: u32,
    pub strategy: StrategyConfig,
    pub methods: MethodsConfig,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct StrategyConfig {
    pub debug: bool,
    pub execution_mode: ExecutionMode,
    pub order: Vec<String>,
    pub ignore_services: Vec<String>,
}

/// Saved as "sequential" or "parallel". Any other string loads as Parallel,
/// as the helper reads it (parseExecutionMode in auth/core/auth_config.cc),
/// so the app shows and saves what applies instead of rejecting the config.
/// A value that is not a string differs: the app rejects the config, while
/// the helper reads a scalar (e.g. `1`, `~`) as parallel.
#[derive(Debug, Serialize, Clone, Copy, PartialEq, Eq, Type)]
#[serde(rename_all = "lowercase")]
pub enum ExecutionMode {
    Sequential,
    Parallel,
}

impl<'de> Deserialize<'de> for ExecutionMode {
    fn deserialize<D: serde::Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        Ok(match String::deserialize(deserializer)?.as_str() {
            "sequential" => ExecutionMode::Sequential,
            _ => ExecutionMode::Parallel,
        })
    }
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct MethodsConfig {
    pub face: FaceMethodConfig,
    pub fingerprint: FingerprintMethodConfig,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct FaceMethodConfig {
    pub enable: bool,
    pub retries: u32,
    pub retry_delay: u32,
    pub camera: Option<String>,
    /// Tried in order at each auth; empty = `camera` + `anti_spoofing.ir_camera`.
    /// See pickCameraProfile in auth/core/camera_profile.h.
    pub camera_profiles: Vec<CameraProfile>,
    pub detection: DetectionConfig,
    pub recognition: RecognitionConfig,
    pub anti_spoofing: AntiSpoofingConfig,
}

/// A colour + IR camera pair. `None` camera = auto-select. `None` IR = the
/// fallback IR camera (`anti_spoofing.ir_camera`, else the first profile IR),
/// or no IR when `allow_without_ir` is set.
#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Default, Type)]
#[serde(default)]
pub struct CameraProfile {
    pub camera: Option<String>,
    pub ir_camera: Option<String>,
    /// Anyone who plugs in a device matching `camera` skips the IR check.
    pub allow_without_ir: bool,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct DetectionConfig {
    pub model_id: String,
    #[specta(type = specta_typescript::Number)]
    pub threshold: f32,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct RecognitionConfig {
    pub model_id: String,
    #[specta(type = specta_typescript::Number)]
    pub threshold: f32,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct AntiSpoofingModelConfig {
    pub model_id: String,
    #[specta(type = specta_typescript::Number)]
    pub threshold: f32,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct AntiSpoofingConfig {
    pub enable: bool,
    pub model: AntiSpoofingModelConfig,
    pub ir_camera: Option<String>,
    pub ir_warmup_delay_ms: i32,
    pub ir_presence_timeout_ms: i32,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
#[serde(default)]
pub struct FingerprintMethodConfig {
    pub enable: bool,
    pub retries: u32,
    pub timeout: u32,
}

// Mirrors the defaults in auth/core/auth_config.h's AntiSpoofingConfig.
const DEFAULT_IR_WARMUP_DELAY_MS: i32 = 300;
const DEFAULT_IR_PRESENCE_TIMEOUT_MS: i32 = 1500;

fn default_ignored_services() -> Vec<String> {
    vec!["polkit-1".to_string(), "pkexec".to_string()]
}

fn get_default_config() -> BiopassConfig {
    BiopassConfig {
        schema_version: CURRENT_SCHEMA_VERSION,
        strategy: StrategyConfig {
            debug: false,
            execution_mode: ExecutionMode::Parallel,
            order: vec!["face".to_string(), "fingerprint".to_string()],
            ignore_services: default_ignored_services(),
        },
        methods: MethodsConfig {
            face: FaceMethodConfig {
                enable: true,
                retries: 5,
                retry_delay: 200,
                camera: None,
                camera_profiles: Vec::new(),
                detection: DetectionConfig {
                    model_id: "yolov8n-face".to_string(),
                    threshold: 0.5,
                },
                recognition: RecognitionConfig {
                    model_id: "edgeface-s-gamma-05".to_string(),
                    threshold: 0.5,
                },
                anti_spoofing: AntiSpoofingConfig {
                    // Off: the bundled checkpoints reject real faces (#76). Keep in sync
                    // with AntiSpoofingConfig::enable in auth_config.h.
                    enable: false,
                    model: AntiSpoofingModelConfig {
                        model_id: "mobilenetv3-antispoof".to_string(),
                        threshold: 0.8,
                    },
                    ir_camera: None,
                    ir_warmup_delay_ms: DEFAULT_IR_WARMUP_DELAY_MS,
                    ir_presence_timeout_ms: DEFAULT_IR_PRESENCE_TIMEOUT_MS,
                },
            },
            fingerprint: FingerprintMethodConfig {
                enable: false,
                retries: 1,
                timeout: 5000,
            },
        },
    }
}

// Missing fields take these defaults (#[serde(default)] on each struct), so a
// config that lacks a field keeps the rest of the user's values. Unknown
// fields are ignored on load and dropped on save.
impl Default for BiopassConfig {
    fn default() -> Self {
        get_default_config()
    }
}

macro_rules! default_from_config {
    ($($ty:ty => $($field:ident).+;)*) => {
        $(impl Default for $ty {
            fn default() -> Self {
                get_default_config().$($field).+
            }
        })*
    };
}

default_from_config! {
    StrategyConfig => strategy;
    MethodsConfig => methods;
    FaceMethodConfig => methods.face;
    DetectionConfig => methods.face.detection;
    RecognitionConfig => methods.face.recognition;
    AntiSpoofingConfig => methods.face.anti_spoofing;
    AntiSpoofingModelConfig => methods.face.anti_spoofing.model;
    FingerprintMethodConfig => methods.fingerprint;
}

/// An inclusive range a config value must be in.
#[derive(Debug, Serialize, Clone, Copy, PartialEq)]
pub struct Range<T> {
    pub min: T,
    pub max: T,
}

/// The one copy of the config value ranges. Exported to the frontend form as
/// CONFIG_LIMITS in app/src/bindings.ts, and to auth/test/config/limits.yaml,
/// which the config_golden ctest checks against the kMax*, kMinThreshold and
/// kMaxThreshold constants in auth/core/auth_config.h. The minima other than
/// the threshold's are the app's own: the helper only clamps from above.
#[derive(Debug, Serialize, Clone, Copy, PartialEq)]
pub struct ConfigLimits {
    pub face_retries: Range<u32>,
    pub retry_delay_ms: Range<u32>,
    pub ir_warmup_delay_ms: Range<i32>,
    pub ir_presence_timeout_ms: Range<i32>,
    pub fingerprint_retries: Range<u32>,
    pub fingerprint_timeout_ms: Range<u32>,
    pub threshold: Range<f32>,
}

pub const CONFIG_LIMITS: ConfigLimits = ConfigLimits {
    face_retries: Range { min: 1, max: 10 },
    retry_delay_ms: Range { min: 0, max: 5000 },
    ir_warmup_delay_ms: Range { min: 0, max: 5000 },
    ir_presence_timeout_ms: Range { min: 0, max: 10000 },
    fingerprint_retries: Range { min: 1, max: 5 },
    fingerprint_timeout_ms: Range { min: 1, max: 10000 },
    threshold: Range { min: 0.0, max: 1.0 },
};

/// Brings retry, delay and timeout values into the ranges the helper uses,
/// so a hand-edited config.yaml shows (and saves) what actually applies
/// instead of failing form validation on fields the form may not even show.
fn clamp_limits(methods: &mut MethodsConfig) {
    let limits = CONFIG_LIMITS;
    let face = &mut methods.face;
    face.retries = face
        .retries
        .clamp(limits.face_retries.min, limits.face_retries.max);
    face.retry_delay = face.retry_delay.min(limits.retry_delay_ms.max);
    let ir = &mut face.anti_spoofing;
    ir.ir_warmup_delay_ms = ir
        .ir_warmup_delay_ms
        .clamp(limits.ir_warmup_delay_ms.min, limits.ir_warmup_delay_ms.max);
    ir.ir_presence_timeout_ms = ir.ir_presence_timeout_ms.clamp(
        limits.ir_presence_timeout_ms.min,
        limits.ir_presence_timeout_ms.max,
    );

    let fp = &mut methods.fingerprint;
    fp.retries = fp.retries.clamp(
        limits.fingerprint_retries.min,
        limits.fingerprint_retries.max,
    );
    // 0 used to mean "wait forever"; the helper now treats it as the maximum.
    if fp.timeout == 0 || fp.timeout > limits.fingerprint_timeout_ms.max {
        fp.timeout = limits.fingerprint_timeout_ms.max;
    }
}

/// Parses config.yaml. A config the app can't read is an error, never
/// defaults: the UI must not show (and then save) defaults over it.
///
/// - YAML that doesn't parse, isn't a mapping, or has a value of the wrong
///   type: error.
/// - schema_version newer than ours: error, so an older app can't downgrade
///   a config written by a newer helper.
/// - schema_version older than ours or missing (pre-v2): defaults. The helper
///   ignores such a config, and the v2 migration drops the old settings.
///   Nothing is written until the user saves.
pub(crate) fn parse_config(content: &str) -> Result<BiopassConfig, String> {
    let value: yaml_serde::Value = yaml_serde::from_str(content)
        .map_err(|e| format!("config.yaml is not valid YAML: {}", e))?;
    if value.is_null() {
        return Ok(get_default_config());
    }
    if !value.is_mapping() {
        return Err("config.yaml is not a YAML mapping".to_string());
    }

    let schema_version = match value.get("schema_version") {
        None => 0,
        Some(v) => v
            .as_u64()
            .ok_or_else(|| "config.yaml schema_version is not a number".to_string())?,
    };
    let current = u64::from(CURRENT_SCHEMA_VERSION);
    if schema_version > current {
        return Err(format!(
            "config.yaml has schema_version {}, newer than this app's {}; update Biopass",
            schema_version, current
        ));
    }
    if schema_version < current {
        eprintln!(
            "Warning: config.yaml schema_version {} is older than {}; using defaults",
            schema_version, current
        );
        return Ok(get_default_config());
    }

    let mut config: BiopassConfig = yaml_serde::from_value(value)
        .map_err(|e| format!("config.yaml has an invalid value: {}", e))?;
    clamp_limits(&mut config.methods);
    Ok(config)
}

/// config.yaml as the store keeps it (see store::save_store).
pub(crate) fn to_yaml(config: &BiopassConfig) -> Result<String, String> {
    yaml_serde::to_string(config).map_err(|e| format!("Failed to serialize config: {}", e))
}

/// Settings that make face login easier to fool than the defaults. A config
/// imported from Biopass 1.x keeps its values, so the app points them out
/// (as `biopass-store import` does).
pub(crate) fn weaker_than_defaults(config: &BiopassConfig) -> Vec<String> {
    let face = &config.methods.face;
    if !face.enable {
        return Vec::new();
    }
    let defaults = get_default_config().methods.face;
    let mut out = Vec::new();
    let mut low = |what: &str, value: f32, default: f32| {
        if value < default {
            out.push(format!(
                "{what} threshold is {value}, lower than the default {default}"
            ));
        }
    };
    low(
        "Face detection",
        face.detection.threshold,
        defaults.detection.threshold,
    );
    low(
        "Face recognition",
        face.recognition.threshold,
        defaults.recognition.threshold,
    );
    if face.anti_spoofing.enable {
        low(
            "Anti-spoofing",
            face.anti_spoofing.model.threshold,
            defaults.anti_spoofing.model.threshold,
        );
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::models::{KnownModel, ModelTask, KNOWN_MODELS};

    fn known_model(slug: &str) -> &'static KnownModel {
        KNOWN_MODELS
            .iter()
            .find(|m| m.slug == slug)
            .unwrap_or_else(|| panic!("default model '{slug}' is not a built-in model"))
    }

    /// `value` as YAML under a header naming the test that writes it.
    fn generated_yaml<T: Serialize>(test: &str, value: &T) -> String {
        format!(
            "# Generated by {test} in app/src-tauri/src/config.rs. Do not edit.\n{}",
            yaml_serde::to_string(value).unwrap()
        )
    }

    /// The config_golden ctest (auth/test/config_golden) checks the helper
    /// reads these defaults as its own BiopassConfig{}.
    #[test]
    fn defaults_yaml_is_up_to_date() {
        crate::golden::check(
            "auth/test/config/defaults.yaml",
            &generated_yaml("defaults_yaml_is_up_to_date", &get_default_config()),
        );
    }

    /// The config_golden ctest checks these against the helper's kMax*,
    /// kMinThreshold and kMaxThreshold.
    #[test]
    fn limits_yaml_is_up_to_date() {
        crate::golden::check(
            "auth/test/config/limits.yaml",
            &generated_yaml("limits_yaml_is_up_to_date", &CONFIG_LIMITS),
        );
    }

    #[test]
    fn defaults_are_within_limits() {
        let methods = get_default_config().methods;
        let mut clamped = methods.clone();
        clamp_limits(&mut clamped);
        assert_eq!(clamped, methods);
    }

    #[test]
    fn out_of_range_limits_are_clamped_on_load() {
        let mut config = get_default_config();
        config.methods.face.retries = 50;
        config.methods.face.retry_delay = 60000;
        config.methods.face.anti_spoofing.ir_warmup_delay_ms = 20000;
        config.methods.face.anti_spoofing.ir_presence_timeout_ms = 15000;
        config.methods.fingerprint.retries = 0;
        config.methods.fingerprint.timeout = 0;
        let yaml = yaml_serde::to_string(&config).unwrap();

        let loaded = parse_config(&yaml).unwrap();
        let face = &loaded.methods.face;
        assert_eq!(face.retries, 10);
        assert_eq!(face.retry_delay, 5000);
        assert_eq!(face.anti_spoofing.ir_warmup_delay_ms, 5000);
        assert_eq!(face.anti_spoofing.ir_presence_timeout_ms, 10000);
        assert_eq!(loaded.methods.fingerprint.retries, 1);
        // 0 used to mean "wait forever"; the helper treats it as the maximum.
        assert_eq!(loaded.methods.fingerprint.timeout, 10000);
    }

    #[test]
    fn clamping_touches_nothing_else() {
        let mut config = get_default_config();
        config.methods.face.anti_spoofing.ir_warmup_delay_ms = -5;
        let yaml = yaml_serde::to_string(&config).unwrap();
        let loaded = parse_config(&yaml).unwrap();
        assert_eq!(loaded.methods.face.anti_spoofing.ir_warmup_delay_ms, 0);
        assert_eq!(
            loaded.methods.face,
            FaceMethodConfig {
                anti_spoofing: AntiSpoofingConfig {
                    ir_warmup_delay_ms: 0,
                    ..config.methods.face.anti_spoofing.clone()
                },
                ..config.methods.face.clone()
            }
        );
        assert_eq!(loaded.methods.fingerprint, config.methods.fingerprint);
    }

    #[test]
    fn default_disables_ai_anti_spoofing() {
        let anti_spoofing = get_default_config().methods.face.anti_spoofing;
        assert!(!anti_spoofing.enable);
        // Preselected model if the user turns it on in the UI.
        assert_eq!(anti_spoofing.model.model_id, "mobilenetv3-antispoof");
        assert_eq!(anti_spoofing.model.threshold, 0.8);
        assert_eq!(anti_spoofing.ir_camera, None);
    }

    #[test]
    fn default_models_are_builtin_with_matching_task() {
        let face = get_default_config().methods.face;
        assert_eq!(
            known_model(&face.detection.model_id).task,
            ModelTask::Detection
        );
        assert_eq!(
            known_model(&face.recognition.model_id).task,
            ModelTask::Recognition
        );
        assert_eq!(
            known_model(&face.anti_spoofing.model.model_id).task,
            ModelTask::AntiSpoofing
        );
    }

    #[test]
    fn saved_anti_spoofing_choice_is_preserved() {
        let mut config = get_default_config();
        config.methods.face.anti_spoofing.enable = true;
        config.methods.face.anti_spoofing.model.model_id = "minifas-v2".to_string();
        config.methods.face.anti_spoofing.model.threshold = 0.6;
        let yaml = yaml_serde::to_string(&config).unwrap();

        assert_eq!(parse_config(&yaml).unwrap(), config);
    }

    #[test]
    fn camera_profiles_round_trip_in_order() {
        let mut config = get_default_config();
        config.methods.face.camera_profiles = vec![
            CameraProfile {
                camera: Some("/dev/v4l/by-id/usb-Dock-video-index0".to_string()),
                ir_camera: None,
                allow_without_ir: true,
            },
            CameraProfile {
                camera: Some("/dev/v4l/by-path/pci-0-usb-0:8:1.0-video-index0".to_string()),
                ir_camera: Some("/dev/video2".to_string()),
                allow_without_ir: false,
            },
            CameraProfile::default(),
        ];
        let yaml = yaml_serde::to_string(&config).unwrap();

        assert_eq!(parse_config(&yaml).unwrap(), config);
    }

    #[test]
    fn legacy_camera_fields_load_without_profiles() {
        let yaml = format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera: /dev/video0\n    anti_spoofing:\n      ir_camera: /dev/video2\n"
        );
        let face = parse_config(&yaml).unwrap().methods.face;
        assert_eq!(face.camera.as_deref(), Some("/dev/video0"));
        assert_eq!(face.anti_spoofing.ir_camera.as_deref(), Some("/dev/video2"));
        assert!(face.camera_profiles.is_empty());
    }

    // The helper reads these the same way (parseCameraProfiles in
    // auth_config.cc): null is no profiles, other non-lists are errors.
    #[test]
    fn camera_profiles_null_is_empty() {
        let yaml = format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles: ~\n"
        );
        assert!(parse_config(&yaml)
            .unwrap()
            .methods
            .face
            .camera_profiles
            .is_empty());
    }

    #[test]
    fn camera_profiles_not_a_list_of_maps_is_an_error() {
        for value in [
            "5",
            "[/dev/video0]",
            "[{camera: [1]}]",
            "[{allow_without_ir: [1]}]",
            // Only YAML 1.2 bools, as readStrictBool in auth_config.cc.
            "[{allow_without_ir: yes}]",
            "[{allow_without_ir: on}]",
            "[{allow_without_ir: 'true'}]",
            "[{allow_without_ir: ~}]",
        ] {
            let yaml = format!(
                "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles: {value}\n"
            );
            assert!(parse_config(&yaml).is_err(), "{value}");
        }
    }

    // readStrictBool in auth_config.cc accepts the same spellings.
    #[test]
    fn allow_without_ir_takes_yaml_1_2_bools() {
        for (value, expected) in [
            ("true", true),
            ("True", true),
            ("TRUE", true),
            ("false", false),
            ("False", false),
            ("FALSE", false),
        ] {
            let yaml = format!(
                "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles: [{{allow_without_ir: {value}}}]\n"
            );
            let face = parse_config(&yaml).unwrap().methods.face;
            assert_eq!(
                face.camera_profiles[0].allow_without_ir, expected,
                "{value}"
            );
        }
    }

    #[test]
    fn camera_profile_missing_field_is_none() {
        let yaml = format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles:\n    - camera: /dev/video0\n"
        );
        let face = parse_config(&yaml).unwrap().methods.face;
        assert_eq!(
            face.camera_profiles,
            vec![CameraProfile {
                camera: Some("/dev/video0".to_string()),
                ir_camera: None,
                allow_without_ir: false,
            }]
        );
    }

    fn custom_config() -> BiopassConfig {
        let mut config = get_default_config();
        config.strategy.debug = true;
        config.methods.face.enable = false;
        config.methods.face.retries = 3;
        config
    }

    #[test]
    fn missing_field_takes_its_default_only() {
        let mut yaml: yaml_serde::Value =
            yaml_serde::from_str(&yaml_serde::to_string(&custom_config()).unwrap()).unwrap();
        let face = yaml["methods"]["face"].as_mapping_mut().unwrap();
        face.remove("retries");
        face.remove("detection");
        let yaml = yaml_serde::to_string(&yaml).unwrap();

        let loaded = parse_config(&yaml).unwrap();
        let defaults = get_default_config();
        assert_eq!(loaded.methods.face.retries, defaults.methods.face.retries);
        assert_eq!(
            loaded.methods.face.detection,
            defaults.methods.face.detection
        );
        // Everything else keeps the user's values.
        assert!(!loaded.methods.face.enable);
        assert!(loaded.strategy.debug);
    }

    #[test]
    fn unknown_field_does_not_reject_the_config() {
        let yaml = yaml_serde::to_string(&custom_config()).unwrap() + "added_later: 1\n";
        assert_eq!(parse_config(&yaml).unwrap(), custom_config());
    }

    #[test]
    fn unparseable_config_is_an_error() {
        assert!(parse_config("not: [valid").is_err());
        assert!(parse_config("just a string").is_err());
    }

    #[test]
    fn wrong_value_type_is_an_error() {
        let yaml = yaml_serde::to_string(&custom_config())
            .unwrap()
            .replace("retries: 3", "retries: three");
        assert!(parse_config(&yaml).is_err());
    }

    #[test]
    fn newer_schema_is_an_error() {
        let mut config = custom_config();
        config.schema_version = CURRENT_SCHEMA_VERSION + 1;
        let yaml = yaml_serde::to_string(&config).unwrap();
        assert!(parse_config(&yaml).is_err());
    }

    #[test]
    fn older_schema_is_replaced_by_defaults() {
        let mut config = custom_config();
        config.schema_version = CURRENT_SCHEMA_VERSION - 1;
        let yaml = yaml_serde::to_string(&config).unwrap();
        assert_eq!(parse_config(&yaml).unwrap(), get_default_config());

        // No schema_version: a pre-v2 config, which the helper also ignores.
        let unversioned = "appearance: dark\nmodels: []\n";
        assert_eq!(parse_config(unversioned).unwrap(), get_default_config());
        assert_eq!(parse_config("").unwrap(), get_default_config());
    }

    /// Biopass 1.x kept the theme in config.yaml; it is now the webview's.
    #[test]
    fn saved_config_has_no_appearance() {
        let yaml = format!("schema_version: {CURRENT_SCHEMA_VERSION}\nappearance: dark\n");
        let saved = to_yaml(&parse_config(&yaml).unwrap()).unwrap();
        assert!(!saved.contains("appearance"), "{saved}");
    }

    #[test]
    fn low_thresholds_are_pointed_out() {
        let mut config = get_default_config();
        assert!(weaker_than_defaults(&config).is_empty());

        config.methods.face.recognition.threshold = 0.1;
        config.methods.face.anti_spoofing.model.threshold = 0.1;
        let warnings = weaker_than_defaults(&config);
        // AI anti-spoofing is off: its threshold does not apply.
        assert_eq!(warnings.len(), 1, "{warnings:?}");
        assert!(warnings[0].starts_with("Face recognition"), "{warnings:?}");

        config.methods.face.anti_spoofing.enable = true;
        config.methods.face.detection.threshold = 0.0;
        assert_eq!(weaker_than_defaults(&config).len(), 3);

        config.methods.face.enable = false;
        assert!(weaker_than_defaults(&config).is_empty());
    }

    /// The execution_mode a save writes back after loading `value`.
    fn reloaded_execution_mode(value: &str) -> Result<String, String> {
        let yaml = format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nstrategy:\n  execution_mode: {value}\n"
        );
        let config = parse_config(&yaml)?;
        let saved: yaml_serde::Value =
            yaml_serde::from_str(&yaml_serde::to_string(&config).unwrap()).unwrap();
        Ok(saved["strategy"]["execution_mode"]
            .as_str()
            .unwrap()
            .to_string())
    }

    #[test]
    fn execution_mode_is_saved_as_loaded() {
        for mode in ["sequential", "parallel"] {
            assert_eq!(reloaded_execution_mode(mode).unwrap(), mode);
        }
        let missing = format!("schema_version: {CURRENT_SCHEMA_VERSION}\nstrategy: {{}}\n");
        let json = serde_json::to_value(parse_config(&missing).unwrap()).unwrap();
        assert_eq!(json["strategy"]["execution_mode"], "parallel");
    }

    /// The frontend gets and sends the same strings.
    #[test]
    fn execution_mode_json_is_the_yaml_string() {
        let mut config = get_default_config();
        config.strategy.execution_mode = ExecutionMode::Sequential;
        let json = serde_json::to_value(&config).unwrap();
        assert_eq!(json["strategy"]["execution_mode"], "sequential");
        assert_eq!(
            serde_json::from_value::<BiopassConfig>(json).unwrap(),
            config
        );
    }

    #[test]
    fn unknown_execution_mode_loads_as_parallel() {
        // As the helper reads it.
        for mode in ["bogus", "Sequential", "''"] {
            assert_eq!(reloaded_execution_mode(mode).unwrap(), "parallel", "{mode}");
        }
    }

    #[test]
    fn non_string_execution_mode_is_an_error() {
        for mode in ["[sequential]", "~", "1"] {
            assert!(reloaded_execution_mode(mode).is_err(), "{mode}");
        }
    }
}
