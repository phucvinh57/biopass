import { AlertTriangle, Download, Info } from "lucide-react";
import { type ReactNode, useCallback, useEffect, useState } from "react";
import { toast } from "sonner";
import { SAVE_CANCELLED } from "@/bindings";
import { cmd } from "@/commands";
import { Button } from "@/components/ui/button";
import type { Model, StoreView } from "@/types/config";

function Notice({
  tone,
  children,
}: {
  tone: "info" | "warning";
  children: ReactNode;
}) {
  const Icon = tone === "warning" ? AlertTriangle : Info;
  const color =
    tone === "warning"
      ? "border-amber-500/40 bg-amber-500/10"
      : "border-blue-500/40 bg-blue-500/10";
  return (
    <div
      className={`flex items-start gap-3 rounded-md border p-3 text-sm ${color}`}
    >
      <Icon className="mt-0.5 h-4 w-4 shrink-0" />
      <div className="min-w-0 flex-1">{children}</div>
    </div>
  );
}

/**
 * What the user has to know or do about their saved data
 * (/var/lib/biopass): data left in the home folder by Biopass 1.x, model
 * files that are not installed, a store that is not theirs, and saved
 * settings that are less safe than the defaults.
 */
export function StoreNotices() {
  const [view, setView] = useState<StoreView | null>(null);
  const [models, setModels] = useState<Model[]>([]);
  const [installing, setInstalling] = useState(false);

  const load = useCallback(async () => {
    try {
      setView(await cmd.config.load());
    } catch (err) {
      // The configuration page shows the error.
      console.error("Failed to load the store:", err);
    }
    try {
      setModels(await cmd.models.list());
    } catch (err) {
      console.error("Failed to list models:", err);
    }
  }, []);

  useEffect(() => {
    load();
    const off = cmd.config.onChanged(load);
    const unlisten = cmd.models.onDefaultsUpdated(load);
    return () => {
      off();
      unlisten.then((fn) => fn());
    };
  }, [load]);

  async function installModels() {
    setInstalling(true);
    try {
      const installed = await cmd.models.installDefaults();
      if (installed.length > 0) toast.success("Installed the AI models");
    } catch (err) {
      if (String(err) === SAVE_CANCELLED) toast.info(String(err));
      else toast.error(`${err}`);
    } finally {
      setInstalling(false);
      load();
    }
  }

  const missing = models.filter((m) => m.source === "builtin" && !m.installed);
  const notices: ReactNode[] = [];

  if (view?.legacy_data) {
    notices.push(
      <Notice key="legacy" tone="warning">
        <p className="font-medium">
          Your settings from Biopass 1.x were not moved
        </p>
        <p className="mt-1 text-muted-foreground">
          Biopass now keeps its data outside your home folder. Run{" "}
          <code className="font-mono">sudo biopass-migrate</code> in a terminal
          to move your settings and faces, then reopen Biopass. Until then, face
          login is off. Saving here starts from scratch instead.
        </p>
      </Notice>,
    );
  }
  if (view?.state === "stale" || view?.state === "unreadable") {
    notices.push(
      <Notice key="stale" tone="warning">
        <p className="font-medium">
          {view.state === "stale"
            ? "The saved data belongs to a previous account"
            : "The saved data could not be read"}
        </p>
        <p className="mt-1 text-muted-foreground">
          {view.state === "stale"
            ? "An account that had your user id before left settings and faces behind. They are not used."
            : "Biopass can't use what is saved for your account."}{" "}
          Saving replaces it with what you set up here.
        </p>
      </Notice>,
    );
  }
  if (missing.length > 0) {
    notices.push(
      <Notice key="models" tone="info">
        <div className="flex items-center justify-between gap-3">
          <div>
            <p className="font-medium">AI models are not installed</p>
            <p className="mt-1 text-muted-foreground">
              Face login needs {missing.length} model
              {missing.length === 1 ? "" : "s"} installed for this computer. An
              administrator's password is required.
            </p>
          </div>
          <Button
            type="button"
            size="sm"
            onClick={installModels}
            disabled={installing}
            className="shrink-0 cursor-pointer"
          >
            <Download className="mr-2 h-4 w-4" />
            {installing ? "Installing..." : "Install models"}
          </Button>
        </div>
      </Notice>,
    );
  }
  if (view && view.warnings.length > 0) {
    notices.push(
      <Notice key="weak" tone="warning">
        <p className="font-medium">Less safe than the defaults</p>
        <ul className="mt-1 list-disc pl-5 text-muted-foreground">
          {view.warnings.map((warning) => (
            <li key={warning}>{warning}</li>
          ))}
        </ul>
      </Notice>,
    );
  }
  if (view?.pending.models_changed) {
    notices.push(
      <Notice key="pending-models" tone="info">
        Your model list has unsaved changes. Press Save on the Configuration
        page to keep them.
      </Notice>,
    );
  }

  if (notices.length === 0) return null;
  return <div className="flex flex-col gap-2 px-6 pt-6">{notices}</div>;
}
