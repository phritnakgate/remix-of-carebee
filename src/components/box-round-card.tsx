import { useState } from "react";
import { useMutation, useQueryClient } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { Check, PackagePlus, RotateCcw } from "lucide-react";
import { toast } from "sonner";
import type { Device, Dose } from "@/lib/medication";
import { toDateKey, doseStatus, scheduleSlotLabel } from "@/lib/medication";
import { blocksRefill, boxControls, isMissedBoxRound, refillMedicineKey } from "@/lib/box-control";
import { confirmBoxRound, setBoxRefill } from "@/lib/box-control.functions";
import { useI18n, type DictKey } from "@/lib/i18n";
import { useMqttSession } from "@/lib/mqtt-session";
import { Button } from "./ui/button";
import { fmtTime, StatusBadge } from "./med-ui";

const errors: Record<string, DictKey> = {
  BOX_CONTROL_SETUP_REQUIRED: "boxControlSetupRequired",
  BOX_NOT_ACCESSIBLE: "boxControlFailed",
  BOX_CONTROL_CONFLICT: "boxControlConflict",
  BOX_COMMAND_PENDING: "boxCommandPending",
  BOX_NO_ROUND: "refillNoRound",
  REFILL_DATE_INVALID: "refillDateInvalid",
  REFILL_ROUND_TAKEN: "refillRoundTaken",
  REFILL_ROUND_MISSED: "refillRoundMissed",
  REFILL_PREVIOUS_PENDING: "refillPreviousPending",
  REFILL_EMPTY_REQUIRED: "refillEmptyRequired",
  REFILL_MEDICINES_CHANGED: "refillMedicinesChanged",
  BOX_TEST_REQUIRES_CLOSED_ROUND: "boxTestRequiresClosedRound",
  BOX_TEST_NOT_CURRENT: "boxTestNotCurrent",
  BOX_TEST_TIME_REQUIRED: "boxTestTimeRequired",
};
const deviceErrors: Record<string, DictKey> = {
  RESULT_PENDING: "refillPendingResult",
  REFILL_NOT_CURRENT: "boxControlConflict",
  READING_UNSTABLE: "boxReadingUnstable",
  CAPTURE_TIMEOUT: "boxCaptureTimeout",
  CAPTURE_BUSY: "boxCaptureBusy",
  CALIBRATION_REQUIRED: "boxCalibrationRequired",
  LOAD_TOO_SMALL: "boxAutomaticUnavailable",
  THRESHOLD_NOT_READY: "boxAutomaticUnavailable",
  EMPTY_REFERENCE_REQUIRED: "refillEmptyRequired",
  ROUND_EXPIRED_OR_CLOCK_NOT_READY: "boxRoundClockInvalid",
};

function nextDate(date: string) {
  const next = new Date(date + "T12:00:00Z");
  next.setUTCDate(next.getUTCDate() + 1);
  return next.toISOString().slice(0, 10);
}

export function BoxRoundCard({
  device,
  compartment,
  date,
  doses,
  now,
  refillOnly = false,
}: {
  device: Device;
  compartment: number;
  date: string;
  doses: Dose[];
  now: Date;
  refillOnly?: boolean;
}) {
  const { t } = useI18n();
  const qc = useQueryClient();
  const { connections } = useMqttSession();
  const confirmRound = useServerFn(confirmBoxRound);
  const refill = useServerFn(setBoxRefill);
  const channel = boxControls(device.last_status)[String(compartment)];
  const allTaken = doses.every((dose) => dose.status === "taken");
  const missed = isMissedBoxRound(
    doses.map((dose) => ({
      status: dose.status === "partial" ? doseStatus(dose.scheduledAt, false, now) : dose.status,
    })),
  );
  const today = toDateKey(now);
  const canTest = date === today && (allTaken || missed);
  const [testSelected, setTestSelected] = useState(
    channel?.refill?.testOnly === true && channel.refill.date === date,
  );
  const testOnly = canTest && testSelected;
  const [testTime, setTestTime] = useState(() => {
    if (channel?.refill?.testOnly && channel.refill.date === today && channel.refill.testTime)
      return channel.refill.testTime;
    const next = new Date(Date.now() + 3 * 60_000);
    return `${String(next.getHours()).padStart(2, "0")}:${String(next.getMinutes()).padStart(2, "0")}`;
  });
  const [showRefill, setShowRefill] = useState(refillOnly);
  const [regularTime, setRegularTime] = useState<string>();
  const [refillDate, setRefillDate] = useState("");
  const [tolerance, setTolerance] = useState(channel?.refill?.tolerance ?? 0.05);
  const [minimumDrop, setMinimumDrop] = useState(channel?.refill?.minimumDrop ?? 0.1);
  const [automaticOverride, setAutomaticOverride] = useState<boolean>();
  const currentRefill = channel?.refill;
  // A wrong alarm time may already show as missed. Allow correction of
  // today's existing setup, but don't start a missed dose until rescheduled.
  const correctingMissed = missed && currentRefill?.date === date && !currentRefill.testOnly;
  const minRefillDate = canTest && !correctingMissed ? nextDate(date) : date;
  const savedRefillDate = currentRefill && !currentRefill.testOnly ? currentRefill.date : "";
  const selectedDate = refillDate || savedRefillDate;
  const targetDate = testOnly ? date : selectedDate >= minRefillDate ? selectedDate : minRefillDate;
  const filling =
    currentRefill?.date === targetDate && !!currentRefill.testOnly === testOnly
      ? currentRefill
      : undefined;
  const savedAutomatic = filling?.stage !== "ready" ? filling?.automatic : undefined;
  const automatic = automaticOverride ?? savedAutomatic ?? true;
  const hardwareTest =
    currentRefill?.testOnly && currentRefill.date === date && currentRefill.stage === "ready";
  const testFinished =
    hardwareTest &&
    (currentRefill.testResult === "complete" || currentRefill.testResult === "stopped");
  const stopTest = hardwareTest && !testFinished;
  const pending = blocksRefill(channel, today);
  const cancelling = pending && channel?.command?.type === "cancel_refill";
  const restartable =
    filling &&
    (filling.stage === "empty_ready" ||
      (filling.stage === "ready" && (!testOnly || !testFinished)));
  const scheduledTime = fmtTime(doses[0]!.schedule.dose_time);
  const editingSchedule = filling?.stage === "cancelled" && !testOnly;
  const timeChanged = editingSchedule && regularTime !== undefined && regularTime !== scheduledTime;
  const confirmation =
    channel?.command?.type === "confirm_taken" &&
    !channel.command.testOnly &&
    channel.command.scheduledDate === date
      ? channel
      : undefined;
  function refresh() {
    void qc.invalidateQueries({ queryKey: ["devices"] });
    void qc.invalidateQueries({ queryKey: ["dose_logs"] });
    void qc.invalidateQueries({ queryKey: ["medicines"] });
    window.dispatchEvent(new Event("carebee-schedule-changed"));
  }
  function failed(error: Error) {
    toast.error(t(errors[error.message] ?? "boxControlFailed"));
  }
  const confirm = useMutation({
    mutationFn: () =>
      confirmRound({
        data: {
          deviceId: device.id,
          compartment,
          date,
          ...(stopTest ? { testRefillId: currentRefill.id } : {}),
        },
      }),
    onSuccess: () => {
      refresh();
      toast.success(t(stopTest ? "boxTestStopQueued" : "boxRoundConfirmed"));
    },
    onError: failed,
  });
  const saveTime = useMutation({
    mutationFn: async (time: string) => {
      const slot = doses[0]!.schedule.box_slot;
      if (!slot || !editingSchedule) throw new Error("BOX_CONTROL_CONFLICT");
      const { supabase } = await import("@/integrations/supabase/client");
      const { rtcDb } = await import("@/lib/rtc-db");
      const { error } = await rtcDb(supabase).rpc("set_box_channel_schedule", {
        _device_id: device.id,
        _box_slot: slot,
        _time: time,
      });
      if (error) throw error;
    },
    onSuccess: async () => {
      await qc.invalidateQueries({ queryKey: ["schedules"] });
      window.dispatchEvent(new Event("carebee-schedule-changed"));
      toast.success(t("saved"));
    },
    onError: failed,
  });
  const cancel = useMutation({
    mutationFn: (id: string) =>
      refill({
        data: {
          deviceId: device.id,
          compartment,
          date: targetDate,
          action: "cancel",
          refillId: id,
          testOnly,
        },
      }),
    onSuccess: () => {
      setRegularTime(undefined);
      refresh();
    },
    onError: failed,
  });
  const capture = useMutation({
    mutationFn: (action: "start" | "finish") =>
      refill({
        data: {
          deviceId: device.id,
          compartment,
          date: targetDate,
          action,
          refillId: filling?.id,
          tolerance,
          minimumDrop,
          automatic,
          testOnly,
          ...(testOnly ? { testTime } : {}),
        },
      }),
    onSuccess: refresh,
    onError: failed,
  });
  const setupLocked = pending || cancel.isPending || saveTime.isPending || capture.isPending;
  const status = allTaken
    ? "taken"
    : doses.some((dose) => dose.status === "partial")
      ? "partial"
      : missed
        ? "missed"
        : "pending";
  const connected = connections[device.id]?.state === "connected";
  const recipeChanged =
    currentRefill?.date === date &&
    currentRefill.stage !== "cancelled" &&
    currentRefill.medicineKey !== refillMedicineKey(doses);
  const missedTarget = missed && !testOnly && targetDate === date;
  return (
    <article className="space-y-3 rounded-2xl border bg-card p-3 shadow-soft sm:p-4">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <div>
          <h4 className="text-xl font-bold">
            {fmtTime(doses[0]!.schedule.dose_time)} · {t("compartment")} {compartment}
          </h4>
          <p className="text-sm text-muted-foreground">
            {t(scheduleSlotLabel(doses[0]!.schedule))}
          </p>
        </div>
        <StatusBadge status={status} />
      </div>
      <ul className="space-y-2">
        {doses.map((dose) => (
          <li
            key={dose.key}
            className="flex items-center justify-between gap-3 rounded-xl border p-3"
          >
            <div className="min-w-0">
              <p className="break-words font-semibold">
                {dose.medicine.name}
                {dose.medicine.dosage && (
                  <span className="font-normal text-muted-foreground">
                    {" "}
                    · {dose.medicine.dosage}
                  </span>
                )}
              </p>
              <p className="text-sm text-muted-foreground">
                {dose.medicine.pills_per_dose} {t("pills")}
              </p>
            </div>
            <StatusBadge status={dose.status} />
          </li>
        ))}
      </ul>
      {(!refillOnly || stopTest || missed) && (
        <div className="flex flex-wrap gap-2">
          <Button
            variant="success"
            disabled={
              confirm.isPending ||
              capture.isPending ||
              cancel.isPending ||
              cancelling ||
              (stopTest ? pending : allTaken && !!confirmation && !confirmation.error)
            }
            onClick={() => {
              if (window.confirm(t(stopTest ? "boxTestStopPrompt" : "boxConfirmAllPrompt")))
                confirm.mutate();
            }}
          >
            <Check aria-hidden />
            {t(stopTest ? "boxTestStop" : allTaken ? "boxSyncConfirmation" : "boxMarkAllTaken")}
          </Button>
          {!refillOnly && (
            <Button variant="outline" onClick={() => setShowRefill(!showRefill)}>
              <PackagePlus aria-hidden />
              {t("boxRefill")}
            </Button>
          )}
        </div>
      )}
      {currentRefill?.testOnly &&
        currentRefill.date === date &&
        currentRefill.stage !== "cancelled" && (
          <p role="status" className="rounded-lg bg-muted p-3 text-sm">
            {t("boxTestNotice")} ·{" "}
            {t(
              currentRefill.testResult === "complete"
                ? "boxTestComplete"
                : currentRefill.testResult === "stopped"
                  ? "boxTestStopped"
                  : "boxTestWaiting",
            )}
          </p>
        )}
      {confirmation && (
        <p role="status" className="text-sm text-muted-foreground">
          {t(
            confirmation.acknowledgedId === confirmation.command?.id && !confirmation.error
              ? "boxDeviceConfirmed"
              : "boxDeviceSyncPending",
          )}
        </p>
      )}
      {channel?.error && (!channel.command || channel.command.scheduledDate >= today) && (
        <p role="alert" className="text-sm text-destructive">
          {t(deviceErrors[channel.error] ?? "boxDeviceActionFailed")}
        </p>
      )}
      {currentRefill?.stage === "ready" && currentRefill.date >= today && (
        <p className="text-sm text-muted-foreground">
          {t("refillReady")} · {currentRefill.date} · {currentRefill.totalGrams?.toFixed(3)}{" "}
          {t("weightGrams")}
          {" · "}
          {t(currentRefill.automatic ? "refillAutomatic" : "refillManual")}
        </p>
      )}
      {recipeChanged && (
        <p role="status" className="text-sm text-destructive">
          {t("refillMedicinesChanged")}
        </p>
      )}
      {showRefill && (
        <div className="space-y-3 rounded-xl border bg-muted/30 p-3">
          {filling?.stage === "cancelled" && (
            <p role="status" className="text-sm font-medium">
              {t("refillCancelled")}
            </p>
          )}
          {canTest && (
            <label className="flex items-start gap-2 text-sm font-medium">
              <input
                type="checkbox"
                checked={testOnly}
                disabled={setupLocked}
                onChange={(event) => {
                  setTestSelected(event.target.checked);
                  setAutomaticOverride(undefined);
                }}
                className="mt-1"
              />
              <span>
                {t("boxTestToday")}
                <span className="block font-normal text-muted-foreground">
                  {t("boxTestNotice")}
                </span>
              </span>
            </label>
          )}
          {testOnly && (
            <label className="block text-sm font-medium">
              {t("boxTestTime")}
              <input
                aria-label={t("boxTestTime")}
                type="time"
                value={restartable ? (filling.testTime ?? testTime) : testTime}
                disabled={setupLocked || !!restartable}
                onChange={(event) => setTestTime(event.target.value)}
                className="ml-2 rounded-md border bg-background px-2 py-1"
              />
            </label>
          )}
          <label className="block text-sm font-medium">
            {t("refillForDate")}
            <input
              aria-label={t("refillForDate")}
              type="date"
              min={testOnly ? date : minRefillDate}
              value={targetDate}
              disabled={testOnly || setupLocked}
              onChange={(event) => {
                setRefillDate(event.target.value);
                setAutomaticOverride(undefined);
              }}
              className="ml-2 rounded-md border bg-background px-2 py-1"
            />
          </label>
          {missed && !testOnly && !editingSchedule && (
            <p className="text-sm text-muted-foreground">{t("refillRoundMissed")}</p>
          )}
          {editingSchedule && (
            <div className="space-y-2">
              <label className="block text-sm font-medium">
                {t("refillEditSchedule")}
                <input
                  type="time"
                  aria-label={t("refillEditSchedule")}
                  className="ml-2 rounded-md border bg-background px-2 py-1"
                  value={regularTime ?? scheduledTime}
                  disabled={pending || saveTime.isPending || capture.isPending}
                  onChange={(event) => setRegularTime(event.target.value)}
                />
              </label>
              <p className="text-sm text-muted-foreground">{t("refillScheduleScope")}</p>
              {timeChanged && (
                <Button
                  variant="outline"
                  disabled={!regularTime || saveTime.isPending || pending}
                  onClick={() => {
                    if (regularTime && window.confirm(t("refillSchedulePrompt")))
                      saveTime.mutate(regularTime);
                  }}
                >
                  {t("save")}
                </Button>
              )}
            </div>
          )}
          {!restartable && !cancelling && (
            <p className="text-sm text-muted-foreground">{t("refillEmptyInstructions")}</p>
          )}
          <details className="space-y-3 rounded-lg border p-3">
            <summary className="cursor-pointer text-sm font-medium">
              {t("refillAdvancedSettings")}
            </summary>
            <label className="block text-sm">
              {t("refillTolerance")}
              <input
                aria-label={t("refillTolerance")}
                type="number"
                min="0.001"
                max="5"
                step="0.001"
                value={tolerance}
                disabled={setupLocked || filling?.stage === "empty_ready"}
                onChange={(event) => setTolerance(Number(event.target.value))}
                className="ml-2 w-24 rounded-md border bg-background px-2 py-1"
              />
            </label>
            <label className="block text-sm">
              {t("refillMinimumDrop")}
              <input
                aria-label={t("refillMinimumDrop")}
                type="number"
                min="0.001"
                max="5"
                step="0.001"
                value={minimumDrop}
                disabled={setupLocked || filling?.stage === "empty_ready"}
                onChange={(event) => setMinimumDrop(Number(event.target.value))}
                className="ml-2 w-24 rounded-md border bg-background px-2 py-1"
              />
            </label>
            <p className="text-sm text-muted-foreground">{t("refillWeightSettingsHint")}</p>
          </details>
          <label className="flex items-start gap-2 text-sm">
            <input
              type="checkbox"
              checked={automatic}
              disabled={setupLocked}
              onChange={(event) => setAutomaticOverride(event.target.checked)}
              className="mt-1"
            />
            <span>
              {t("refillAutomaticChoice")}
              <span className="block text-muted-foreground">{t("refillAutomaticHint")}</span>
            </span>
          </label>
          {!connected && (
            <p role="status" className="text-sm text-muted-foreground">
              {t("boxMqttRequired")}
            </p>
          )}
          {restartable && !pending && (
            <Button
              variant="outline"
              disabled={cancel.isPending || capture.isPending || confirm.isPending}
              onClick={() => {
                if (window.confirm(t("refillCancelPrompt"))) cancel.mutate(filling.id);
              }}
            >
              <RotateCcw aria-hidden /> {t("refillCancel")}
            </Button>
          )}
          {pending || cancel.isPending ? (
            <p role="status" className="font-medium">
              {t(cancelling || cancel.isPending ? "refillCancelling" : "boxWaitingDevice")}
            </p>
          ) : filling?.stage === "empty_ready" ? (
            <>
              <p className="text-sm">{t("refillLoadedInstructions")}</p>
              <Button
                disabled={capture.isPending || missedTarget}
                onClick={() => capture.mutate("finish")}
              >
                {t("refillFinish")}
              </Button>
            </>
          ) : (
            !restartable && (
              <Button
                disabled={
                  capture.isPending ||
                  saveTime.isPending ||
                  timeChanged ||
                  (testOnly && !testTime) ||
                  missedTarget ||
                  !Number.isFinite(tolerance) ||
                  tolerance < 0.001 ||
                  tolerance > 5 ||
                  !Number.isFinite(minimumDrop) ||
                  minimumDrop < 0.001 ||
                  minimumDrop > 5
                }
                onClick={() => capture.mutate("start")}
              >
                {t("refillCaptureEmpty")}
              </Button>
            )
          )}
        </div>
      )}
    </article>
  );
}
