use serde::{Deserialize, Serialize};
use specta::Type;

/// Keep in sync with CURRENT_SCHEMA_VERSION in auth/core/auth_config.h.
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
/// as the helper reads it (parseExecutionMode in auth/core/auth_config.cc).
/// A non-string value is rejected by the app, but the helper reads a scalar
/// (e.g. `1`, `~`) as parallel.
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
    /// Tried in order. Empty means `camera` + `anti_spoofing.ir_camera`
    /// (pickCameraProfile in auth/core/camera_profile.h).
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
    #[serde(skip_serializing_if = "Option::is_none")]
    pub ir_calibration: Option<IrCalibration>,
    #[serde(skip_serializing_if = "Option::is_none")]
    #[specta(type = Option<specta_typescript::Number>)]
    pub ir_area_ratio_tolerance: Option<f32>,
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq, Type)]
pub struct IrCalibration {
    pub rgb_size: [u32; 2],
    pub ir_size: [u32; 2],
    #[specta(type = specta_typescript::Number)]
    pub area_ratio: f32,
}

impl IrCalibration {
    pub(crate) fn is_valid(&self) -> bool {
        self.rgb_size
            .iter()
            .chain(&self.ir_size)
            .all(|&size| (1..=16384).contains(&size))
            && (CONFIG_LIMITS.ir_area_ratio.min..=CONFIG_LIMITS.ir_area_ratio.max)
                .contains(&self.area_ratio)
    }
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

// The defaults of AntiSpoofingConfig in auth/core/auth_config.h; the
// config_golden ctest fails when the two differ.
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
                    // Off: the bundled checkpoints reject real faces.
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

#[derive(Debug, Serialize, Clone, Copy, PartialEq)]
pub struct Range<T> {
    pub min: T,
    pub max: T,
}

/// Exported as CONFIG_LIMITS and to auth/test/config/limits.yaml, which the
/// config_golden ctest checks against auth/core/auth_config.h. Some retry and
/// timeout minima are app-only: the helper clamps those from above.
#[derive(Debug, Serialize, Clone, Copy, PartialEq)]
pub struct ConfigLimits {
    pub face_retries: Range<u32>,
    pub retry_delay_ms: Range<u32>,
    pub ir_warmup_delay_ms: Range<i32>,
    pub ir_presence_timeout_ms: Range<i32>,
    pub fingerprint_retries: Range<u32>,
    pub fingerprint_timeout_ms: Range<u32>,
    pub threshold: Range<f32>,
    pub ir_area_ratio: Range<f32>,
    pub ir_area_ratio_tolerance: Range<f32>,
}

pub const CONFIG_LIMITS: ConfigLimits = ConfigLimits {
    face_retries: Range { min: 1, max: 10 },
    retry_delay_ms: Range { min: 0, max: 5000 },
    ir_warmup_delay_ms: Range { min: 0, max: 5000 },
    ir_presence_timeout_ms: Range { min: 0, max: 10000 },
    fingerprint_retries: Range { min: 1, max: 5 },
    fingerprint_timeout_ms: Range { min: 1, max: 10000 },
    threshold: Range { min: 0.0, max: 1.0 },
    ir_area_ratio: Range {
        min: 0.0625,
        max: 16.0,
    },
    ir_area_ratio_tolerance: Range { min: 1.0, max: 3.0 },
};

/// So a hand-edited config.yaml shows what the helper actually applies.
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
    // 0 means the maximum, as the helper reads it.
    if fp.timeout == 0 || fp.timeout > limits.fingerprint_timeout_ms.max {
        fp.timeout = limits.fingerprint_timeout_ms.max;
    }
}

/// An unreadable config is an error, never defaults: the UI must not save
/// defaults over it. Unknown fields are ignored here and so dropped on save.
///
/// - schema_version newer than ours is an error, so an older app can't
///   downgrade a config.
/// - schema_version older or missing (pre-v2) gives defaults. The helper
///   ignores such a config too.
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
    for profile in &config.methods.face.camera_profiles {
        if let Some(calibration) = &profile.ir_calibration {
            if !calibration.is_valid()
                || profile.camera.as_ref().is_none_or(String::is_empty)
                || profile.ir_camera.as_ref().is_none_or(String::is_empty)
            {
                return Err("config.yaml has an invalid IR calibration".into());
            }
        }
        if profile.ir_area_ratio_tolerance.is_some_and(|tolerance| {
            !(CONFIG_LIMITS.ir_area_ratio_tolerance.min..=CONFIG_LIMITS.ir_area_ratio_tolerance.max)
                .contains(&tolerance)
        }) {
            return Err("config.yaml has an invalid IR area ratio tolerance".into());
        }
    }
    clamp_limits(&mut config.methods);
    Ok(config)
}

pub(crate) fn to_yaml(config: &BiopassConfig) -> Result<String, String> {
    yaml_serde::to_string(config).map_err(|e| format!("Failed to serialize config: {}", e))
}

/// Imported 1.x configs keep their values, so the app points these out.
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
        // 0 means the maximum, as the helper reads it.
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
                ..Default::default()
            },
            CameraProfile {
                camera: Some("/dev/v4l/by-path/pci-0-usb-0:8:1.0-video-index0".to_string()),
                ir_camera: Some("/dev/video2".to_string()),
                allow_without_ir: false,
                ..Default::default()
            },
            CameraProfile::default(),
        ];
        let yaml = yaml_serde::to_string(&config).unwrap();

        assert_eq!(parse_config(&yaml).unwrap(), config);
    }

    #[test]
    fn ir_calibration_round_trips_and_rejects_invalid_values() {
        let prefix = format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles:\n    - camera: /dev/video0\n      ir_camera: /dev/video2\n"
        );
        let yaml = format!("{prefix}      ir_area_ratio_tolerance: 1.5\n      ir_calibration: {{rgb_size: [1280, 720], ir_size: [340, 340], area_ratio: 2.8}}\n");
        let config = parse_config(&yaml).unwrap();
        assert_eq!(parse_config(&to_yaml(&config).unwrap()).unwrap(), config);
        assert_eq!(
            config.methods.face.camera_profiles[0]
                .ir_calibration
                .as_ref()
                .unwrap()
                .area_ratio,
            2.8
        );
        for value in ["0", "4", ".nan", ".inf"] {
            assert!(
                parse_config(&format!("{prefix}      ir_area_ratio_tolerance: {value}\n")).is_err()
            );
        }
        for (size, ratio) in [
            ("0", "2.8"),
            ("1280", ".nan"),
            ("1280", ".inf"),
            ("1280", "17"),
        ] {
            let yaml = format!("{prefix}      ir_calibration: {{rgb_size: [{size}, 720], ir_size: [340, 340], area_ratio: {ratio}}}\n");
            assert!(parse_config(&yaml).is_err());
        }
    }

    #[test]
    fn old_ir_sample_count_loads_but_is_not_saved() {
        let config = parse_config(&format!(
            "schema_version: {CURRENT_SCHEMA_VERSION}\nmethods:\n  face:\n    camera_profiles:\n    - camera: /dev/video0\n      ir_camera: /dev/video2\n      ir_calibration: {{rgb_size: [1280, 720], ir_size: [340, 340], area_ratio: 2.8, samples: 7}}\n"
        )).unwrap();
        let yaml = to_yaml(&config).unwrap();
        assert!(!yaml.contains("samples"));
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
                ..Default::default()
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

        let unversioned = "appearance: dark\nmodels: []\n";
        assert_eq!(parse_config(unversioned).unwrap(), get_default_config());
        assert_eq!(parse_config("").unwrap(), get_default_config());
    }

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
