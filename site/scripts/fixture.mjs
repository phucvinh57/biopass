import {mockIPC, mockWindows} from '/__demo/mocks.js';

const camera = '/dev/video0';
const models = [
  {id: 'yolov8n-face', name: 'YOLOv8n Face', task: 'detection', architecture: 'yolov8n-face', sha256: 'ab'.repeat(32)},
  {id: 'edgeface-s', name: 'EdgeFace S (gamma 0.5)', task: 'recognition', architecture: 'edgeface', sha256: 'cd'.repeat(32)},
].map((model) => ({...model, source: 'builtin', installed: true}));

const view = {
  state: 'absent', generation: 0, legacy_data: false, warnings: [],
  pending: {faces_added: 0, faces_removed: 0, models_changed: false},
  config: {
    schema_version: 2,
    strategy: {debug: false, execution_mode: 'parallel', order: ['face', 'fingerprint'], ignore_services: ['pkexec', 'polkit-1']},
    methods: {
      face: {
        enable: true, camera,
        camera_profiles: [{camera, ir_camera: null, allow_without_ir: true}],
        retries: 3, retry_delay: 500,
        detection: {model_id: models[0].id, threshold: 0.5},
        recognition: {model_id: models[1].id, threshold: 0.65},
        anti_spoofing: {enable: false, model: {model_id: '', threshold: 0.5}, ir_camera: null, ir_warmup_delay_ms: 0, ir_presence_timeout_ms: 0},
      },
      fingerprint: {enable: true, retries: 3, timeout: 5000},
    },
  },
};

const image = new Image();
image.src = '/__demo/portrait.svg';
await image.decode();
const canvas = document.createElement('canvas');
canvas.width = 640;
canvas.height = 360;
canvas.getContext('2d').drawImage(image, 0, 0);
const portrait = canvas.toDataURL('image/jpeg', 0.94);
const faces = [];
const fingers = [];
const unexpected = [];
let preview = false;
let finishEnrollment;
let activeFinger;
let saveCount = 0;

const emit = (event, payload) => window.__TAURI_INTERNALS__.invoke('plugin:event|emit', {event, payload});
window.__demo = {
  unexpected,
  saveCount: () => saveCount,
  frame: () => {
    if (!preview) throw new Error('Face preview is inactive');
    return emit('face-preview-frame', {jpeg: portrait.split(',')[1], width: 640, height: 360, faces: [[244, 48, 396, 258]]});
  },
  scan: () => emit('fingerprint-enroll-status', {done: false, status: 'enroll-stage-passed'}),
  enrollmentPending: () => Boolean(finishEnrollment),
  completeEnrollment: () => {
    if (!finishEnrollment) throw new Error('Fingerprint enrollment is inactive');
    fingers.push(activeFinger);
    finishEnrollment();
    finishEnrollment = undefined;
  },
};

localStorage.setItem('theme', 'dark');
mockWindows('main');
mockIPC((command, args) => {
  switch (command) {
    case 'get_current_username': return 'demo';
    case 'plugin:app|version': return window.__demoVersion;
    case 'load_store': return structuredClone(view);
    case 'get_keyring_status': return {tpm_available: false, saved: false, saved_at_ms: null, pcr7: null};
    case 'list_models': return models.filter((model) => !args.task || model.task === args.task);
    case 'list_video_devices': return [{path: camera, node: camera, aliases: [camera], name: 'Demo camera', label: 'Demo camera', details: ''}];
    case 'list_faces': return structuredClone(faces);
    case 'start_face_preview': preview = true; return null;
    case 'stop_face_preview': preview = false; return null;
    case 'get_face_image': return portrait;
    case 'capture_face_in_session':
      faces.push({name: 'demo-face', pending: true});
      view.pending.faces_added = 1;
      return 'demo-face';
    case 'save_store':
      if (args.request.generation !== view.generation) throw new Error('Unexpected demo generation');
      faces.forEach((face) => {face.pending = false;});
      view.config = structuredClone(args.request.config);
      view.pending.faces_added = 0;
      view.state = 'ok';
      view.generation++;
      saveCount++;
      return null;
    case 'list_enrolled_fingerprints': return [...fingers];
    case 'enroll_fingerprint':
      activeFinger = args.fingerName;
      return new Promise((resolve) => {finishEnrollment = resolve;});
    default:
      unexpected.push(command);
      throw new Error(`Unexpected demo IPC command: ${command}`);
  }
}, {shouldMockEvents: true});
