import { zodResolver } from "@hookform/resolvers/zod";
import { createFileRoute } from "@tanstack/react-router";
import { RotateCcw, Save } from "lucide-react";
import { useCallback, useEffect, useState } from "react";
import { FormProvider, useForm } from "react-hook-form";
import { toast } from "sonner";
import { SAVE_CANCELLED, SAVE_CONFLICT } from "@/bindings";
import { cmd } from "@/commands";
import { Button } from "@/components/ui/button";
import type { BiopassConfig, StoreView } from "@/types/config";
import {
  migrateCameraProfiles,
  withStablePaths,
} from "./-components/face/selectValue";
import { KeyringCard } from "./-components/KeyringCard";
import { MethodConfig } from "./-components/MethodConfig";
import { StrategyConfig } from "./-components/StrategyConfig";
import { biopassConfigSchema, validateConfig } from "./-components/validation";

function ConfigurationRouteComponent() {
  const [view, setView] = useState<StoreView | null>(null);
  // Bumped on every load, so the form (and the face list) starts over from
  // what is saved.
  const [loads, setLoads] = useState(0);
  const [loadError, setLoadError] = useState<string | null>(null);

  const reload = useCallback(async () => {
    try {
      setView(await cmd.config.load());
      setLoads((n) => n + 1);
      setLoadError(null);
    } catch (err) {
      setLoadError(String(err));
    }
  }, []);

  useEffect(() => {
    reload();
  }, [reload]);

  // No form for a config that can't be read: saving it would replace the
  // user's file with whatever the form holds.
  if (loadError) {
    return (
      <div className="w-full max-w-4xl mx-auto p-6">
        <div className="rounded-md border border-destructive/50 bg-destructive/10 p-4 text-sm">
          <p className="font-medium text-destructive">
            Failed to load the Biopass config
          </p>
          {/* The error starts with the file's path. */}
          <p className="mt-1 break-all font-mono text-muted-foreground">
            {loadError}
          </p>
          <p className="mt-1 text-muted-foreground">
            The file is root-owned: fix it with sudo, or run{" "}
            <code className="font-mono">
              pkexec /usr/libexec/biopass/biopass-store reset
            </code>{" "}
            to start over, then reopen this page.
          </p>
        </div>
      </div>
    );
  }

  if (!view) {
    return (
      <div className="flex items-center justify-center p-8">
        <div className="animate-spin rounded-full h-8 w-8 border-b-2 border-primary" />
      </div>
    );
  }

  return (
    <ConfigurationForm
      key={loads}
      initialConfig={view.config}
      generation={view.generation}
      reload={reload}
    />
  );
}

function ConfigurationForm({
  initialConfig,
  generation,
  reload,
}: {
  initialConfig: BiopassConfig;
  /** The saved data the form started from; a save against an older one is refused. */
  generation: number;
  reload: () => Promise<void>;
}) {
  const form = useForm<BiopassConfig>({
    // Legacy camera fields move into profiles; auth picks the same cameras.
    defaultValues: migrateCameraProfiles(structuredClone(initialConfig)),
    resolver: zodResolver(biopassConfigSchema),
  });
  const { isSubmitting } = form.formState;

  // One save writes the settings, the captured and removed faces and the
  // model list together, behind one password prompt.
  async function onSave(values: BiopassConfig) {
    let configToSave = structuredClone(values);

    try {
      configToSave = withStablePaths(
        configToSave,
        await cmd.face.listVideoDevices(),
      );
    } catch (err) {
      // Raw /dev/videoN values still work; they get pinned on a later save.
      console.error("Failed to list video devices:", err);
    }

    try {
      // Inside the try: validateConfig calls commands that can reject.
      const isValid = await validateConfig(configToSave);
      if (!isValid) return;

      await cmd.config.save(configToSave, generation);
      toast.success("Settings saved successfully!");
      await reload();
    } catch (err) {
      const message = String(err);
      if (message === SAVE_CANCELLED) {
        // Nothing was written; the form and the unsaved faces are kept.
        toast.info("Not saved: the password prompt was cancelled.");
      } else if (message === SAVE_CONFLICT) {
        toast.error(message, {
          action: { label: "Reload", onClick: () => void handleReset() },
        });
      } else {
        console.error("Failed to save config:", err);
        toast.error(`Failed to save config: ${message}`);
      }
    }
  }

  const submit = form.handleSubmit(onSave, () => {
    toast.error("Please fix validation errors before saving");
  });

  useEffect(() => {
    function handleSaveShortcut(event: KeyboardEvent) {
      if (
        !(event.ctrlKey || event.metaKey) ||
        event.key.toLowerCase() !== "s"
      ) {
        return;
      }

      event.preventDefault();
      void submit();
    }

    window.addEventListener("keydown", handleSaveShortcut);

    return () => {
      window.removeEventListener("keydown", handleSaveShortcut);
    };
  }, [submit]);

  // Back to what is saved: drops form edits, captured faces, face removals
  // and model list changes.
  async function handleReset() {
    try {
      await cmd.config.discardPending();
    } catch (err) {
      console.error("Failed to discard unsaved changes:", err);
    }
    await reload();
    toast.info("Configuration reset to last saved state");
  }

  return (
    <FormProvider {...form}>
      <form
        onSubmit={submit}
        className="flex flex-col gap-6 w-full max-w-4xl mx-auto p-6"
      >
        <div className="flex justify-between items-center">
          <div>
            <h1 className="text-3xl font-bold bg-linear-to-r from-primary to-purple-500 bg-clip-text text-transparent">
              Biopass Configuration
            </h1>
            <p className="text-sm text-muted-foreground mt-1">
              Manage your authentication methods and execution strategies
            </p>
          </div>
          <div className="flex gap-2">
            <Button
              type="button"
              variant="outline"
              onClick={handleReset}
              disabled={isSubmitting}
              className="flex items-center gap-2 cursor-pointer"
            >
              <RotateCcw className="w-4 h-4" />
              Reset
            </Button>
            <Button
              type="submit"
              disabled={isSubmitting}
              className="flex items-center gap-2 cursor-pointer"
            >
              <Save className="w-4 h-4" />
              {isSubmitting ? "Saving..." : "Save"}
            </Button>
          </div>
        </div>

        <div className="grid gap-6">
          <StrategyConfig />
          <MethodConfig />
          <KeyringCard />
        </div>
      </form>
    </FormProvider>
  );
}

export const Route = createFileRoute("/configuration/")({
  component: ConfigurationRouteComponent,
});
