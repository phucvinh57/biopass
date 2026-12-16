export type ModelSource = "url" | "file";

export interface AddModelForm {
  name: string;
  source: ModelSource;
  url: string;
  filePath: string;
}

export function validateModelName(name: string): string | null {
  return name.trim() ? null : "Please enter a model name";
}

export function validateAddModelForm(form: AddModelForm): string | null {
  const nameError = validateModelName(form.name);
  if (nameError) return nameError;
  if (form.source === "url" && !form.url.trim())
    return "Please enter a download URL";
  if (form.source === "file" && !form.filePath)
    return "Please pick a .onnx file";
  return null;
}

/** Whole percent downloaded, or null while the total size is unknown. */
export function progressPercent(
  downloaded: number,
  total: number | null,
): number | null {
  if (!total || total <= 0) return null;
  return Math.min(100, Math.round((downloaded / total) * 100));
}

export function modelNameFromPath(path: string): string {
  const base = path.split(/[/\\]/).pop() || path;
  return base.replace(/\.onnx$/i, "");
}
