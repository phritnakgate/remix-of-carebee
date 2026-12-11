import type { Json } from "@/integrations/supabase/types";
import { supabaseAdmin } from "@/integrations/supabase/client.server";
import { boxControls, type BoxControls } from "./box-control";
import { doseStatus, readSchedule, scheduleCompartment } from "./medication";
import { timeToMinutes, zonedNow } from "./device-api";

export async function boxRound(
  deviceId: string,
  ownerId: string,
  compartment: number,
  date: string,
) {
  const [meds, schedules, logs, profile] = await Promise.all([
    supabaseAdmin.from("medicines").select("*").eq("owner_id", ownerId),
    supabaseAdmin.from("medication_schedules").select("*").eq("owner_id", ownerId),
    supabaseAdmin.from("dose_logs").select("*").eq("owner_id", ownerId).eq("scheduled_date", date),
    supabaseAdmin.from("profiles").select("timezone").eq("id", ownerId).maybeSingle(),
  ]);
  const error = meds.error ?? schedules.error ?? logs.error ?? profile.error;
  if (error) throw error;
  const medicines = new Map(
    (meds.data ?? [])
      .filter((medicine) => medicine.active && medicine.device_id === deviceId)
      .map((medicine) => [medicine.id, medicine]),
  );
  const weekday = new Date(date + "T12:00:00Z").getUTCDay();
  const timezone = profile.data?.timezone || "Asia/Bangkok";
  const now = new Date();
  const local = zonedNow(timezone, now);
  const localNow = new Date(
    Date.parse(local.date + "T00:00:00Z") +
      local.minutes * 60_000 +
      local.second * 1000 +
      now.getMilliseconds(),
  );
  return (schedules.data ?? [])
    .map(readSchedule)
    .filter((schedule) => {
      const medicine = medicines.get(schedule.medicine_id);
      if (
        !medicine ||
        !schedule.box_slot ||
        scheduleCompartment(schedule, medicine) !== compartment ||
        !schedule.days_of_week.includes(weekday) ||
        (schedule.ends_on && schedule.ends_on <= date)
      )
        return false;
      const created = zonedNow(timezone, new Date(schedule.created_at));
      return (
        created.date < date ||
        (created.date === date &&
          created.minutes * 60 + created.second <=
            Number(schedule.dose_time.slice(0, 2)) * 3600 +
              Number(schedule.dose_time.slice(3, 5)) * 60)
      );
    })
    .map((schedule) => {
      const log = logs.data?.find((log) => log.schedule_id === schedule.id);
      const scheduledAt = new Date(
        Date.parse(date + "T00:00:00Z") + timeToMinutes(schedule.dose_time) * 60_000,
      );
      return {
        medicine: medicines.get(schedule.medicine_id)!,
        schedule,
        log,
        status: doseStatus(scheduledAt, !!log, localNow),
      };
    });
}

export async function validateRefillDate(ownerId: string, date: string) {
  const { data, error } = await supabaseAdmin
    .from("profiles")
    .select("timezone")
    .eq("id", ownerId)
    .maybeSingle();
  if (error) throw error;
  const today = zonedNow(data?.timezone || "Asia/Bangkok").date;
  const last = new Date(today + "T12:00:00Z");
  last.setUTCDate(last.getUTCDate() + 7);
  if (date < today || date > last.toISOString().slice(0, 10))
    throw new Error("REFILL_DATE_INVALID");
  return today;
}

// Web operations write control metadata only. They never update device contact timestamps.
export async function updateBoxControls(
  deviceId: string,
  change: (previous: BoxControls) => Promise<BoxControls>,
) {
  for (let attempt = 0; attempt < 4; attempt++) {
    const { data: device, error } = await supabaseAdmin
      .from("devices")
      .select("last_status")
      .eq("id", deviceId)
      .eq("mode", "real")
      .single();
    if (error) throw error;
    const previous = device.last_status;
    const controls = await change(boxControls(previous));
    const status =
      previous && typeof previous === "object" && !Array.isArray(previous) ? previous : {};
    const query = supabaseAdmin
      .from("devices")
      .update({
        last_status: { ...status, box_control: controls } as Json,
      })
      .eq("id", deviceId)
      .eq("mode", "real");
    if (previous === null) query.is("last_status", null);
    else query.filter("last_status", "eq", JSON.stringify(previous));
    const result = await query.select("id").maybeSingle();
    if (result.error) throw result.error;
    if (result.data) return;
  }
  throw new Error("BOX_CONTROL_CONFLICT");
}
