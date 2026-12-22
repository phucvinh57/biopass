import { ChevronDown, ChevronUp, Plus, Trash2 } from "lucide-react";
import { useState } from "react";
import { useFieldArray, useFormContext, useWatch } from "react-hook-form";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Label } from "@/components/ui/label";
import type { BiopassConfig, VideoDeviceInfo } from "@/types/config";
import { FIELD_UPDATE } from "../fieldUpdate";
import { VideoDeviceSelect } from "./VideoDeviceSelect";

interface Props {
  videoDevices: VideoDeviceInfo[];
}

/** Auth uses the first profile whose camera is connected (see pickCameraProfile in auth/core/camera_profile.h). */
export function CameraProfilesSection({ videoDevices }: Props) {
  const {
    control,
    formState: { errors },
  } = useFormContext<BiopassConfig>();
  const { fields, append, remove, move } = useFieldArray({
    control,
    name: "methods.face.camera_profiles",
  });
  const profiles = useWatch<BiopassConfig, "methods.face.camera_profiles">({
    name: "methods.face.camera_profiles",
  });

  const [confirmNoIr, setConfirmNoIr] = useState<number | null>(null);
  const profilesError = errors.methods?.face?.camera_profiles;
  const profilesErrorMessage =
    profilesError?.root?.message ?? profilesError?.message;

  return (
    <div className="p-4 rounded-lg bg-muted/50 border border-border/50 space-y-3">
      <div>
        <h4 className="font-medium text-sm">Camera Profiles</h4>
        <p className="text-xs text-muted-foreground">
          The first profile whose camera is connected is used. Add at least one.
        </p>
      </div>

      {fields.map((field, index) => (
        <CameraProfileRow
          key={field.id}
          index={index}
          isLast={index === fields.length - 1}
          profile={profiles?.[index]}
          cameraError={profilesError?.[index]?.camera?.message}
          irError={profilesError?.[index]?.ir_camera?.message}
          videoDevices={videoDevices}
          onMove={move}
          onRemove={remove}
          onAskNoIr={setConfirmNoIr}
        />
      ))}

      <NoIrConfirmDialog
        profileIndex={confirmNoIr}
        onClose={() => setConfirmNoIr(null)}
      />

      {profilesErrorMessage && (
        <p className="text-xs text-destructive">{profilesErrorMessage}</p>
      )}

      <Button
        type="button"
        variant="outline"
        size="sm"
        onClick={() =>
          append({ camera: null, ir_camera: null, allow_without_ir: false })
        }
      >
        <Plus />
        Add profile
      </Button>
    </div>
  );
}

type CameraProfile =
  BiopassConfig["methods"]["face"]["camera_profiles"][number];

interface RowProps {
  index: number;
  isLast: boolean;
  profile: CameraProfile | undefined;
  cameraError: string | undefined;
  irError: string | undefined;
  videoDevices: VideoDeviceInfo[];
  onMove: (from: number, to: number) => void;
  onRemove: (index: number) => void;
  /** The user picked "None" as the IR camera: ask before dropping the IR check. */
  onAskNoIr: (index: number) => void;
}

function CameraProfileRow({
  index,
  isLast,
  profile,
  cameraError,
  irError,
  videoDevices,
  onMove,
  onRemove,
  onAskNoIr,
}: RowProps) {
  const { setValue } = useFormContext<BiopassConfig>();
  const hasIr = Boolean(profile?.ir_camera);
  return (
    <div className="@container space-y-2">
      <div className="flex items-end gap-2">
        <div className="flex min-w-0 flex-1 flex-col gap-2 @xl:flex-row">
          <div className="grid min-w-0 flex-1 grid-cols-1 gap-1">
            <Label
              htmlFor={`profile-camera-${index}`}
              className="text-xs text-muted-foreground"
            >
              {index + 1}. Camera
            </Label>
            <VideoDeviceSelect
              id={`profile-camera-${index}`}
              value={profile?.camera}
              onChange={(value) => {
                setValue(
                  `methods.face.camera_profiles.${index}.ir_calibration`,
                  undefined,
                  FIELD_UPDATE,
                );
                setValue(
                  `methods.face.camera_profiles.${index}.camera`,
                  value,
                  FIELD_UPDATE,
                );
              }}
              videoDevices={videoDevices}
              unavailableLabel="Camera not connected"
              placeholder="Select camera"
            />
            {cameraError && (
              <p className="text-xs text-destructive">{cameraError}</p>
            )}
          </div>
          <div className="grid min-w-0 flex-1 grid-cols-1 gap-1">
            <Label
              htmlFor={`profile-ir-${index}`}
              className="text-xs text-muted-foreground"
            >
              IR Camera
            </Label>
            <VideoDeviceSelect
              id={`profile-ir-${index}`}
              value={profile?.ir_camera}
              onChange={(value) => {
                if (!value) {
                  onAskNoIr(index);
                  return;
                }
                setValue(
                  `methods.face.camera_profiles.${index}.ir_calibration`,
                  undefined,
                  FIELD_UPDATE,
                );
                setValue(
                  `methods.face.camera_profiles.${index}.ir_camera`,
                  value,
                  FIELD_UPDATE,
                );
                setValue(
                  `methods.face.camera_profiles.${index}.allow_without_ir`,
                  false,
                  FIELD_UPDATE,
                );
              }}
              videoDevices={videoDevices}
              offLabel="None"
              unavailableLabel="IR camera not connected"
              placeholder="Select IR camera"
              unset={!profile?.allow_without_ir}
            />
            {irError && <p className="text-xs text-destructive">{irError}</p>}
          </div>
        </div>
        <Button
          type="button"
          variant="ghost"
          size="icon"
          aria-label="Move up"
          disabled={index === 0}
          onClick={() => onMove(index, index - 1)}
        >
          <ChevronUp />
        </Button>
        <Button
          type="button"
          variant="ghost"
          size="icon"
          aria-label="Move down"
          disabled={isLast}
          onClick={() => onMove(index, index + 1)}
        >
          <ChevronDown />
        </Button>
        <Button
          type="button"
          variant="ghost"
          size="icon"
          aria-label="Remove profile"
          onClick={() => onRemove(index)}
        >
          <Trash2 />
        </Button>
      </div>
      {hasIr && profile?.camera === profile?.ir_camera && (
        <p className="text-xs text-muted-foreground">
          IR camera is also the main camera: enrol and sign in with IR only.
        </p>
      )}
    </div>
  );
}

function NoIrConfirmDialog({
  profileIndex,
  onClose,
}: {
  /** null while closed. */
  profileIndex: number | null;
  onClose: () => void;
}) {
  const { setValue } = useFormContext<BiopassConfig>();
  return (
    <Dialog
      open={profileIndex !== null}
      onOpenChange={(open) => {
        if (!open) onClose();
      }}
    >
      <DialogContent>
        <DialogHeader>
          <DialogTitle>Use this profile without IR?</DialogTitle>
          <DialogDescription>
            Face login with profile {(profileIndex ?? 0) + 1} won't check the IR
            camera, so a photo or screen may pass. Anyone who plugs in a camera
            matching this profile gets the same.
          </DialogDescription>
        </DialogHeader>
        <DialogFooter>
          <Button type="button" variant="outline" onClick={onClose}>
            Cancel
          </Button>
          <Button
            type="button"
            variant="destructive"
            onClick={() => {
              if (profileIndex !== null) {
                const base =
                  `methods.face.camera_profiles.${profileIndex}` as const;
                setValue(`${base}.ir_calibration`, undefined, FIELD_UPDATE);
                setValue(`${base}.ir_camera`, null, FIELD_UPDATE);
                setValue(`${base}.allow_without_ir`, true, FIELD_UPDATE);
              }
              onClose();
            }}
          >
            Use without IR
          </Button>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  );
}
