import { lidCycle, passes } from "./lid-weight";
import { createServerFn } from "@tanstack/react-start";
import { z } from "zod";
import { requireSupabaseAuth } from "@/integrations/supabase/auth-middleware";
import { rtcDb } from "./rtc-db";
import {
  requestRefillCancellation,
  blocksRefill,
  isMissedBoxRound,
  refillMedicineKey,
  type BoxCommand,
} from "./box-control";

const roundSchema = z.object({
  deviceId: z.string().uuid(),
  compartment: z.number().int().min(1).max(6),
  date: z.string().date(),
});

export const confirmBoxRound = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(roundSchema.extend({ testRefillId: z.string().uuid().optional() }))
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id")
      .eq("id", data.deviceId)
      .eq("owner_id", context.userId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("BOX_NOT_ACCESSIBLE");
    if (data.testRefillId) {
      const { updateBoxControls } = await import("./box-control.server");
      const commandId = crypto.randomUUID();
      await updateBoxControls(data.deviceId, async (controls) => {
        const channel = controls[String(data.compartment)];
        if (
          !channel?.refill?.testOnly ||
          channel.refill.stage !== "ready" ||
          blocksRefill(channel, data.date) ||
          channel.refill.id !== data.testRefillId ||
          channel.refill.date !== data.date
        )
          throw new Error("BOX_TEST_NOT_CURRENT");
        return {
          ...controls,
          [String(data.compartment)]: {
            ...channel,
            error: undefined,
            command: {
              id: commandId,
              sequence: (channel.command?.sequence ?? 0) + 1,
              type: "confirm_taken",
              compartment: data.compartment,
              scheduledDate: data.date,
              refillId: data.testRefillId,
              testOnly: true,
            },
          },
        };
      });
      return { confirmed: 0 };
    }
    const { supabaseAdmin } = await import("@/integrations/supabase/client.server");
    const result = await rtcDb(supabaseAdmin).rpc("confirm_box_compartment_manually", {
      _device_id: data.deviceId,
      _compartment: data.compartment,
      _date: data.date,
      _command_id: crypto.randomUUID(),
      _actor_id: context.userId,
    });
    if (result.error) {
      if (result.error.code === "PGRST202" || result.error.code === "42883")
        throw new Error("BOX_CONTROL_SETUP_REQUIRED");
      throw result.error;
    }
    return { confirmed: result.data };
  });

export const setBoxRefill = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(
    z.union([
      roundSchema.extend({
        action: z.literal("cancel"),
        refillId: z.string().uuid(),
        testOnly: z.boolean(),
      }),
      roundSchema.extend({
        action: z.enum(["start", "finish"]),
        refillId: z.string().uuid().optional(),
        tolerance: z.number().min(0.001).max(5),
        minimumDrop: z.number().min(0.001).max(5),
        automatic: z.boolean(),
        testOnly: z.boolean().default(false),
        testTime: z
          .string()
          .regex(/^([01]\d|2[0-3]):[0-5]\d$/)
          .optional(),
      }),
    ]),
  )
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id,owner_id")
      .eq("id", data.deviceId)
      .eq("owner_id", context.userId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("BOX_NOT_ACCESSIBLE");
    const { boxRound, updateBoxControls, validateRefillDate } =
      await import("./box-control.server");
    const ownerId = device.data.owner_id;
    const today = await validateRefillDate(ownerId, data.date);
    if (data.testOnly && data.date !== today) throw new Error("BOX_TEST_REQUIRES_CLOSED_ROUND");
    if (data.action === "cancel") {
      const key = String(data.compartment);
      const commandId = crypto.randomUUID();
      await updateBoxControls(data.deviceId, async (controls) => ({
        ...controls,
        [key]: requestRefillCancellation(
          controls[key] ?? {},
          data.compartment,
          data.date,
          data.refillId,
          data.testOnly,
          commandId,
          today,
        ),
      }));
      return { refillId: data.refillId };
    }
    if (data.testOnly && !data.testTime) throw new Error("BOX_TEST_TIME_REQUIRED");
    const commandId = crypto.randomUUID();
    const refillId = data.action === "start" ? crypto.randomUUID() : data.refillId;
    await updateBoxControls(data.deviceId, async (controls) => {
      const key = String(data.compartment);
      const channel = controls[key] ?? {};
      if (blocksRefill(channel, today)) throw new Error("BOX_COMMAND_PENDING");
      const doses = await boxRound(data.deviceId, ownerId, data.compartment, data.date);
      if (!doses.length) throw new Error("BOX_NO_ROUND");
      const alreadyTaken = doses.every((dose) => dose.log);
      const missed = isMissedBoxRound(doses);
      if (data.testOnly) {
        if (!alreadyTaken && !missed) throw new Error("BOX_TEST_REQUIRES_CLOSED_ROUND");
      } else {
        if (alreadyTaken) throw new Error("REFILL_ROUND_TAKEN");
        if (missed) throw new Error("REFILL_ROUND_MISSED");
      }
      if (data.action === "start" && data.date > today) {
        const current = await boxRound(data.deviceId, ownerId, data.compartment, today);
        if (current.some((dose) => !dose.log) && !isMissedBoxRound(current))
          throw new Error("REFILL_PREVIOUS_PENDING");
      }
      const medicineKey = refillMedicineKey(doses);
      if (data.action === "start" && channel.refill && channel.refill.stage !== "cancelled") {
        if (
          channel.refill.date !== data.date ||
          (channel.refill.stage === "ready" && channel.refill.medicineKey === medicineKey)
        ) {
          const previous = await boxRound(
            data.deviceId,
            ownerId,
            data.compartment,
            channel.refill.date,
          );
          if (previous.some((dose) => !dose.log) && !isMissedBoxRound(previous))
            throw new Error("REFILL_PREVIOUS_PENDING");
        }
      }
      if (data.action === "finish" && channel.refill?.medicineKey !== medicineKey)
        throw new Error("REFILL_MEDICINES_CHANGED");
      if (
        data.action === "finish" &&
        (!refillId ||
          channel.refill?.id !== refillId ||
          channel.refill.date !== data.date ||
          channel.refill.stage !== "empty_ready" ||
          !!channel.refill.testOnly !== data.testOnly)
      )
        throw new Error("REFILL_EMPTY_REQUIRED");
      const command: BoxCommand = {
        id: commandId,
        type: data.action === "start" ? "capture_empty" : "capture_loaded",
        sequence: (channel.command?.sequence ?? 0) + 1,
        compartment: data.compartment,
        scheduledDate: data.date,
        refillId,
        tolerance: data.action === "finish" ? channel.refill!.tolerance : data.tolerance,
        minimumDrop:
          data.action === "finish"
            ? (channel.refill!.minimumDrop ?? data.minimumDrop)
            : data.minimumDrop,
        automatic: data.automatic,
        testOnly: data.testOnly,
        ...(data.testOnly
          ? { testTime: data.action === "finish" ? channel.refill!.testTime : data.testTime }
          : {}),
      };
      return {
        ...controls,
        [key]: {
          ...channel,
          error: undefined,
          command,
          refill:
            data.action === "start"
              ? {
                  id: refillId!,
                  date: data.date,
                  stage: "empty_pending",
                  tolerance: data.tolerance,
                  minimumDrop: data.minimumDrop,
                  automatic: data.automatic,
                  testOnly: data.testOnly,
                  ...(data.testOnly ? { testTime: data.testTime } : {}),
                  ...(data.testOnly ? { testResult: "waiting" as const } : {}),
                  medicineKey,
                }
              : { ...channel.refill!, stage: "fill_pending", automatic: data.automatic },
        },
      };
    });
    return { refillId };
  });

// A lid check records relative readings only. capture_empty changes the active
// refill and must still run through setBoxRefill with its schedule checks.
export const saveLidWeights = createServerFn({ method: "POST" })
  .middleware([requireSupabaseAuth])
  .validator(
    z.object({
      deviceId: z.string().uuid(),
      cycles: z.array(lidCycle.refine(passes)).min(1).max(6),
    }),
  )
  .handler(async ({ data, context }) => {
    const device = await context.supabase
      .from("devices")
      .select("id")
      .eq("id", data.deviceId)
      .eq("owner_id", context.userId)
      .eq("mode", "real")
      .maybeSingle();
    if (device.error) throw device.error;
    if (!device.data) throw new Error("BOX_NOT_ACCESSIBLE");
    const { updateBoxControls } = await import("./box-control.server");
    const savedAt = new Date().toISOString();
    await updateBoxControls(data.deviceId, async (controls) => {
      const next = { ...controls };
      for (const cycle of data.cycles) {
        const key = String(cycle.compartment);
        next[key] = { ...controls[key], lidCycle: { ...cycle, savedAt } };
      }
      return next;
    });
    return { savedAt };
  });
