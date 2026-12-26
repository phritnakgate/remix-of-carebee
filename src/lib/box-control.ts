import { savedLidCycle } from "./lid-weight";
import { z } from "zod";
import type { DeviceStatusPayload, Dose, DoseStatus } from "./medication";
import { scheduleCompartment } from "./medication";

export function isMissedBoxRound(doses: ReadonlyArray<{ status: DoseStatus }>) {
  return (
    doses.some((dose) => dose.status === "missed") &&
    doses.every((dose) => dose.status === "taken" || dose.status === "missed")
  );
}

export const boxCommandSchema = z.object({
  id: z.string().uuid(),
  sequence: z.number().int().positive().max(4294967295),
  type: z.enum(["capture_empty", "capture_loaded", "cancel_refill", "confirm_taken"]),
  compartment: z.number().int().min(1).max(6),
  scheduledDate: z.string().date(),
  refillId: z.string().uuid().optional(),
  tolerance: z.number().positive().max(5).optional(),
  minimumDrop: z.number().positive().max(5).optional(),
  automatic: z.boolean().optional(),
  testOnly: z.boolean().optional(),
  testTime: z
    .string()
    .regex(/^([01]\d|2[0-3]):[0-5]\d$/)
    .optional(),
});
export type BoxCommand = z.infer<typeof boxCommandSchema>;

export const refillSchema = z.object({
  id: z.string().uuid(),
  date: z.string().date(),
  stage: z.enum(["empty_pending", "empty_ready", "fill_pending", "ready", "cancelled"]),
  tolerance: z.number().positive().max(5),
  minimumDrop: z.number().positive().max(5).optional(),
  automatic: z.boolean(),
  testOnly: z.boolean().optional(),
  testTime: z
    .string()
    .regex(/^([01]\d|2[0-3]):[0-5]\d$/)
    .optional(),
  testResult: z.enum(["waiting", "complete", "stopped"]).optional(),
  medicineKey: z.string().optional(),
  emptyGrams: z.number().finite().optional(),
  loadedGrams: z.number().finite().optional(),
  totalGrams: z.number().finite().optional(),
});
export const channelControlSchema = z.object({
  lidCycle: savedLidCycle.optional(),
  refill: refillSchema.optional(),
  command: boxCommandSchema.optional(),
  acknowledgedId: z.string().uuid().optional(),
  error: z.string().max(160).optional(),
});
export type ChannelControl = z.infer<typeof channelControlSchema>;
// Expired captures cannot be executed. Keep real manual confirmations
// pending until acknowledged, even when the device reconnects tomorrow.
export function blocksRefill(channel: ChannelControl | undefined, today: string) {
  const cmd = channel?.command;
  return (
    !!cmd &&
    !channel.error &&
    cmd.id !== channel.acknowledgedId &&
    (cmd.scheduledDate >= today || (cmd.type === "confirm_taken" && !cmd.testOnly))
  );
}

export type BoxControls = Record<string, ChannelControl>;

export function requestRefillCancellation(
  channel: ChannelControl,
  compartment: number,
  date: string,
  refillId: string,
  testOnly: boolean,
  commandId: string,
  today: string,
): ChannelControl {
  if (blocksRefill(channel, today)) throw new Error("BOX_COMMAND_PENDING");
  const refill = channel.refill;
  if (
    !refill ||
    refill.id !== refillId ||
    refill.date !== date ||
    !!refill.testOnly !== testOnly ||
    date < today ||
    (refill.stage !== "ready" && refill.stage !== "empty_ready") ||
    (refill.testOnly && refill.testResult === "complete")
  )
    throw new Error("BOX_CONTROL_CONFLICT");
  return {
    ...channel,
    error: undefined,
    command: {
      id: commandId,
      type: "cancel_refill",
      sequence: (channel.command?.sequence ?? 0) + 1,
      compartment,
      scheduledDate: date,
      refillId,
      testOnly,
    },
  };
}

export function refillMedicineKey(
  doses: ReadonlyArray<{
    medicine: { id: string; name: string; dosage: string | null; pills_per_dose: number };
    schedule: { id: string };
  }>,
) {
  return JSON.stringify(
    doses
      .map(({ medicine, schedule }) => ({
        schedule: schedule.id,
        medicine: medicine.id,
        name: medicine.name,
        dosage: medicine.dosage,
        pills: medicine.pills_per_dose,
      }))
      .sort((a, b) => a.schedule.localeCompare(b.schedule)),
  );
}

export function boxControls(status: unknown): BoxControls {
  const parsed = z
    .object({ box_control: z.record(channelControlSchema).optional() })
    .safeParse(status);
  return parsed.success ? (parsed.data.box_control ?? {}) : {};
}

export function pendingBoxCommands(status: unknown): BoxCommand[] {
  return Object.values(boxControls(status))
    .filter(
      (channel) =>
        channel.command && !channel.error && channel.acknowledgedId !== channel.command.id,
    )
    .map((channel) => channel.command!);
}

export const boxCommandAckSchema = z.object({
  type: z.literal("box_command_ack"),
  deviceId: z.string().uuid(),
  commandId: z.string().uuid(),
  compartment: z.number().int().min(1).max(6),
  scheduledDate: z.string().date(),
  ok: z.boolean(),
  error: z.string().max(160).optional(),
  emptyGrams: z.number().finite().optional(),
  loadedGrams: z.number().finite().optional(),
  totalGrams: z.number().finite().optional(),
});
export type BoxCommandAck = z.infer<typeof boxCommandAckSchema>;

// Called only with a report authenticated by the box key.
export function acknowledgeBoxCommand(previous: DeviceStatusPayload, ack: BoxCommandAck) {
  const controls = boxControls(previous);
  const key = String(ack.compartment);
  const channel = controls[key];
  if (
    !channel?.command ||
    channel.command.id !== ack.commandId ||
    channel.command.scheduledDate !== ack.scheduledDate
  )
    return null;
  if (channel.acknowledgedId === ack.commandId) return previous;
  let refill = channel.refill;
  if (ack.ok && channel.command.type === "cancel_refill") {
    if (
      !refill ||
      refill.id !== channel.command.refillId ||
      refill.date !== ack.scheduledDate ||
      !!refill.testOnly !== !!channel.command.testOnly
    )
      return null;
    // Keep the ID as a tombstone so late reports cannot confirm a cancelled round.
    refill = {
      id: refill.id,
      date: refill.date,
      stage: "cancelled",
      tolerance: refill.tolerance,
      minimumDrop: refill.minimumDrop,
      automatic: refill.automatic,
      testOnly: refill.testOnly,
    };
  }
  if (ack.ok && channel.command.type === "capture_empty") {
    if (!refill || !Number.isFinite(ack.emptyGrams)) return null;
    refill = { ...refill, stage: "empty_ready", emptyGrams: ack.emptyGrams };
  }
  if (ack.ok && channel.command.type === "capture_loaded") {
    if (
      !refill ||
      !Number.isFinite(ack.loadedGrams) ||
      !Number.isFinite(ack.totalGrams) ||
      !Number.isFinite(ack.emptyGrams)
    )
      return null;
    refill = {
      ...refill,
      stage: "ready",
      emptyGrams: ack.emptyGrams,
      loadedGrams: ack.loadedGrams,
      totalGrams: ack.totalGrams,
    };
  }
  if (!ack.ok && channel.command.type === "capture_loaded" && refill) {
    refill = { ...refill, stage: "empty_ready" };
  }
  if (ack.ok && channel.command.type === "confirm_taken" && channel.command.testOnly && refill) {
    refill = { ...refill, testResult: "stopped" };
  }
  return {
    ...previous,
    box_control: {
      ...controls,
      [key]: {
        ...channel,
        ...(refill ? { refill } : {}),
        acknowledgedId: ack.commandId,
        ...(ack.ok ? { error: undefined } : { error: ack.error || "DEVICE_REJECTED" }),
      },
    },
  };
}

export const boxTestResultSchema = z.object({
  type: z.literal("box_test_result"),
  deviceId: z.string().uuid(),
  compartment: z.number().int().min(1).max(6),
  scheduledDate: z.string().date(),
  refillId: z.string().uuid(),
  weight: z.number().finite().nullable().optional(),
});

export function recordBoxTestResult(
  previous: DeviceStatusPayload,
  report: z.infer<typeof boxTestResultSchema>,
) {
  const controls = boxControls(previous);
  const key = String(report.compartment);
  const channel = controls[key];
  if (
    !channel?.refill?.testOnly ||
    channel.refill.id !== report.refillId ||
    channel.refill.date !== report.scheduledDate ||
    channel.refill.stage !== "ready"
  )
    return null;
  if (channel.refill.testResult === "stopped") return previous;
  return {
    ...previous,
    box_control: {
      ...controls,
      [key]: {
        ...channel,
        refill: { ...channel.refill, testResult: "complete" as const },
      },
    },
  };
}

export function groupBoxDoses(doses: Dose[]) {
  const groups = new Map<
    string,
    {
      deviceId: string | null;
      compartment: number | null;
      date: string;
      doses: Dose[];
      grouped: boolean;
    }
  >();
  for (const dose of doses) {
    const deviceId = dose.medicine.device_id ?? null;
    const compartment = deviceId ? scheduleCompartment(dose.schedule, dose.medicine) : null;
    const grouped = !!deviceId && !!dose.schedule.box_slot && dose.schedule.box_slot !== "bedtime";
    const key = grouped ? `${deviceId}/${compartment}/${dose.date}` : dose.key;
    const group = groups.get(key) ?? { deviceId, compartment, date: dose.date, doses: [], grouped };
    group.doses.push(dose);
    groups.set(key, group);
  }
  return [...groups.values()];
}
