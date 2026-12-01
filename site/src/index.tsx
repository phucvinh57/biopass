import React from "react";
import {AbsoluteFill, Composition, Easing, Img, Sequence, interpolate, registerRoot, staticFile, useCurrentFrame} from "remotion";
import shots from "../public/captures/shots.json";
import "./style.css";

const fps = 30;
const width = 1920;
const height = 1080;
const ease = Easing.bezier(0.22, 1, 0.36, 1);
const palette = {violet: "#bda8ff", mint: "#8ce5c1"};

type Shot = keyof typeof shots;
type Beat = {at: number; shot: Shot; note: string};
type Chapter = {start: number; end: number; label: string; title: string; description: string; beats: Beat[]; staged?: boolean};

const chapters: Chapter[] = [
  {
    start: 3, end: 8, label: "Configuration", title: "Choose how\nyou sign in",
    description: "Manage face recognition and fingerprint authentication from one app.",
    beats: [
      {at: 0, shot: "methods", note: "Enable face recognition, fingerprint, or both."},
    ],
  },
  {
    start: 8, end: 16, label: "Face recognition", title: "Enroll\nyour face",
    description: "Use the camera preview to capture a face sample.",
    staged: true,
    beats: [
      {at: 0, shot: "face-ready", note: "Start the camera in Face Capture."},
      {at: 3, shot: "face-preview", note: "Frame your face and select Capture."},
      {at: 6, shot: "face-saved", note: "The saved sample remains in your face list."},
    ],
  },
  {
    start: 16, end: 23, label: "Fingerprint", title: "Enroll\na fingerprint",
    description: "Choose a finger and follow the scanner prompts.",
    staged: true,
    beats: [
      {at: 0, shot: "finger-ready", note: "Select a finger and choose Enroll Finger."},
      {at: 2.5, shot: "finger-scan", note: "The app shows progress as the sensor scans."},
      {at: 5, shot: "finger-done", note: "Your finger appears under Registered Fingers."},
    ],
  },

];

function motion(frame: number, from: number, to: number, start = 0, duration = 24) {
  return interpolate(frame, [start, start + duration], [from, to], {easing: ease, extrapolateLeft: "clamp", extrapolateRight: "clamp"});
}

function Brand() {
  return <div className="brand"><Img src={staticFile("logo.svg")} />Biopass</div>;
}

function Background() {
  return <AbsoluteFill className="background" />;
}

function Hero({end = false}: {end?: boolean}) {
  const frame = useCurrentFrame();
  return <AbsoluteFill className="hero">
    <div className="hero-content" style={{opacity: motion(frame, 0, 1), transform: `translateY(${motion(frame, 26, 0)}px)`}}>
      <div className="logo-tile"><Img src={staticFile("logo.svg")} /></div>
      {end ? <>
        <div className="eyebrow">Releases and setup guides</div>
        <h1 className="address">github.com/phucvinh57/biopass</h1>
      </> : <>
        <div className="eyebrow">Biopass</div>
        <h1>Face and fingerprint<br />sign-in for Linux</h1>
      </>}
    </div>
  </AbsoluteFill>;
}

function Capture({beat, elapsed}: {beat: Beat; elapsed: number}) {
  const rect = shots[beat.shot];
  const cursorX = rect ? rect.x + rect.width * 0.72 : 0;
  const cursorY = rect ? rect.y + rect.height * 0.55 : 0;
  const pointerProgress = motion(elapsed, 0, 1, 8, 28);
  return <div className="capture" style={{opacity: motion(elapsed, .78, 1, 0, 9)}}>
    <Img className="screen" src={staticFile(`captures/${beat.shot}.png`)} />
    {rect && <>
      <div className="focus" style={{left: rect.x - 5, top: rect.y - 5, width: rect.width + 10, height: rect.height + 10, opacity: motion(elapsed, 0, 1, 20, 22)}} />
      <svg className="cursor" width="28" height="34" viewBox="0 0 28 34" style={{
        left: cursorX + (1 - pointerProgress) * 44, top: cursorY + (1 - pointerProgress) * 31, opacity: pointerProgress,
      }}><path d="M3 2v23l6-5 6 11 4-2-6-11 9-1z" fill="#fff" stroke="#211b36" strokeWidth="2.5" strokeLinejoin="round" /></svg>
    </>}
  </div>;
}

function Tour({chapter}: {chapter: Chapter}) {
  const frame = useCurrentFrame();
  const beat = [...chapter.beats].reverse().find((item) => frame >= item.at * fps)!;
  const elapsed = frame - beat.at * fps;
  return <AbsoluteFill className="chapter">
    <Brand />
    <div className="copy" style={{opacity: motion(frame, 0, 1), transform: `translateY(${motion(frame, 22, 0)}px)`}}>
      <div className="eyebrow">{chapter.label}</div>
      <h2>{chapter.title}</h2>
      <p>{chapter.description}</p>
    </div>
    <div className="app-window" style={{opacity: motion(frame, 0, 1), transform: `translateY(${motion(frame, 22, 0)}px)`}}>
      <div className="window-bar"><i /><i /><i /><span>Biopass</span>{chapter.staged && <b>Staged demo</b>}</div>
      <Capture beat={beat} elapsed={elapsed} />
    </div>
    <div className="caption" style={{opacity: motion(elapsed, 0, 1, 0, 13)}}>{beat.note}</div>
  </AbsoluteFill>;
}

function SignIn() {
  const frame = useCurrentFrame();
  const matched = frame >= 90;
  const progress = motion(frame, 0, 1, 20, 70);
  const color = matched ? palette.mint : palette.violet;
  return <AbsoluteFill className="chapter">
    <Brand />
    <div className="copy" style={{opacity: motion(frame, 0, 1), transform: `translateY(${motion(frame, 22, 0)}px)`}}>
      <div className="eyebrow">Linux sign-in</div>
      <h2>Use biometrics<br />at sign-in</h2>
      <p>Biopass requires PAM setup. Password fallback depends on your system’s PAM configuration.</p>
    </div>
    <div className="login" style={{opacity: motion(frame, 0, 1)}}>
      <div className="login-label">Simulated sign-in</div>
      <div className="login-icon" style={{color}}>
        <svg width="116" height="116" viewBox="0 0 120 120" fill="none" stroke="currentColor" strokeWidth="4.5" strokeLinecap="round" strokeLinejoin="round">
          <path d="M38 17H17v21m65-21h21v21M17 82v21h21m44 0h21V82" />
          {matched ? <path d="m39 60 15 16 30-33" /> : <><path d="M44 47v4m32-4v4m-16 1v14m-13 7q13 12 26 0" /><path d={`M30 ${34 + progress * 52}h60`} opacity=".55" /></>}
        </svg>
      </div>
      <div className="account">Demo account</div>
      <div className="login-status" style={{color}}>{matched ? "Biometric match" : "Checking biometrics…"}</div>
      <div className="track"><div style={{width: `${progress * 100}%`, background: color}} /></div>
    </div>
  </AbsoluteFill>;
}

function TimeBar() {
  const frame = useCurrentFrame();
  return <div className="timeline">{[0, 3, 8, 16, 23, 31, 35].slice(0, -1).map((start, index) => {
    const end = [3, 8, 16, 23, 31, 35][index];
    const progress = Math.max(0, Math.min(1, (frame / fps - start) / (end - start)));
    return <div key={start} style={{flex: end - start}}><i style={{width: `${progress * 100}%`}} /></div>;
  })}</div>;
}

function BiopassDemo() {
  return <AbsoluteFill>
    <Background />
    <Sequence from={0} durationInFrames={3 * fps} name="Introduction"><Hero /></Sequence>
    {chapters.map((chapter) => <Sequence key={chapter.start} from={chapter.start * fps} durationInFrames={(chapter.end - chapter.start) * fps} name={chapter.label}><Tour chapter={chapter} /></Sequence>)}
    <Sequence from={23 * fps} durationInFrames={8 * fps} name="Linux sign-in"><SignIn /></Sequence>
    <Sequence from={31 * fps} durationInFrames={4 * fps} name="Project links"><Hero end /></Sequence>
    <TimeBar />
  </AbsoluteFill>;
}

registerRoot(() => <Composition id="BiopassDemo" component={BiopassDemo} durationInFrames={35 * fps} fps={fps} width={width} height={height} />);
