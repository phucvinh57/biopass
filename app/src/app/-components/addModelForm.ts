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

export function modelNameFromPath(path: string): string {
  const base = path.split(/[/\\]/).pop() || path;
  return base.replace(/\.onnx$/i, "");
}
