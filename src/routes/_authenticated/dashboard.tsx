import { useQuery } from "@tanstack/react-query";
import { createFileRoute, Link } from "@tanstack/react-router";
import { PartyPopper, Pill, Plus } from "lucide-react";
import { toast } from "sonner";

import { HardwareSummary } from "@/components/hardware-status";
import { BoxRoundCard } from "@/components/box-round-card";
import { groupBoxDoses } from "@/lib/box-control";
import {
  DoseCard,
  EmptyState,
  SimBadge,
  StatTile,
  fmtTime,
  useLongDate,
} from "@/components/med-ui";
import { Button } from "@/components/ui/button";
import { Progress } from "@/components/ui/progress";
import { useActiveBox } from "@/lib/active-box";
import { useI18n } from "@/lib/i18n";
import { scheduleFood, scheduleSlotLabel, summarize, toDateKey, type Dose } from "@/lib/medication";
import { ownProfileQuery } from "@/lib/profile-query";
import { useConfirmDose, useDevices, useDoses, useNow, useUndoDose } from "@/lib/queries";

export const Route = createFileRoute("/_authenticated/dashboard")({
  head: () => ({
    meta: [
      { title: "Today — Smart Medicine Reminder Box" },
      {
        name: "description",
        content: "Today's medicines, taken and missed doses, and reminder box status.",
      },
      { property: "og:title", content: "Today — Smart Medicine Reminder Box" },
      {
        property: "og:description",
        content: "Today's medicines, taken and missed doses, and reminder box status.",
      },
    ],
  }),
  component: Dashboard,
});

function Dashboard() {
  const { t } = useI18n();
  const longDate = useLongDate();
  const { ownerId } = useActiveBox();
  const { data: me } = useQuery(ownProfileQuery(ownerId));
  const now = useNow();
  const today = toDateKey(now);
  const { doses, isLoading } = useDoses([ownerId], [today], now);
  const devices = useDevices(ownerId);
  const boxNames = new Map(
    (devices.data ?? []).filter((d) => d.mode === "real").map((d) => [d.id, d.name]),
  );
  const confirm = useConfirmDose();
  const undo = useUndoDose();
  const groups = groupBoxDoses(doses);
  const realBoxes = (devices.data ?? []).filter((device) => device.mode === "real");
  const groupedKeys = new Set(
    groups
      .filter(
        (group) =>
          group.grouped &&
          group.deviceId &&
          group.compartment &&
          group.compartment <= 6 &&
          realBoxes.some((device) => device.id === group.deviceId),
      )
      .flatMap((group) => group.doses.map((dose) => dose.key)),
  );
  const s = summarize(doses);
  const next = doses.find((d) => d.status === "pending");

  const hour = now.getHours();
  const greeting = hour < 12 ? t("goodMorning") : hour < 17 ? t("goodAfternoon") : t("goodEvening");
  const name = me?.display_name;
  const remainingDoses = doses.filter((dose) => !groupedKeys.has(dose.key));
  function renderDose(dose: Dose) {
    const device = devices.data?.find((item) => item.id === dose.medicine.device_id);
    return (
      <DoseCard
        key={dose.key}
        dose={dose}
        boxName={device?.name}
        busy={confirm.isPending || undo.isPending}
        onTake={() =>
          confirm.mutate(
            {
              dose,
              userId: ownerId,
              ...(device?.mode === "simulated" ? { source: "simulated", deviceId: device.id } : {}),
            },
            {
              onSuccess: () => toast.success(`${dose.medicine.name} — ${t("taken")}`),
              onError: (error) => toast.error(error.message),
            },
          )
        }
        onUndo={() => undo.mutate(dose, { onError: (error) => toast.error(error.message) })}
      />
    );
  }

  return (
    <div className="space-y-5 sm:space-y-6">
      <section className="overflow-hidden rounded-2xl bg-hero p-3.5 shadow-soft sm:p-5">
        <p className="text-lg font-semibold text-muted-foreground">{longDate(now)}</p>
        <h1 className="mt-1 text-3xl font-bold sm:text-4xl">
          {greeting}
          {name ? `, ${name}` : ""}
        </h1>
        {next ? (
          <div className="mt-3 flex flex-wrap items-center gap-3 rounded-xl bg-card/80 p-3">
            <div className="text-3xl font-bold tabular-nums text-primary sm:text-4xl">
              {fmtTime(next.schedule.dose_time)}
            </div>
            <div>
              <p className="text-base font-semibold text-muted-foreground">{t("nextDose")}</p>
              <p className="text-2xl font-bold">
                {next.medicine.name}{" "}
                <span className="text-lg font-medium text-muted-foreground">
                  ·{" "}
                  {t(
                    next.schedule.box_slot
                      ? scheduleSlotLabel(next.schedule)
                      : `food_${scheduleFood(next.schedule, next.medicine)}`,
                  )}
                  {next.medicine.device_id && boxNames.has(next.medicine.device_id)
                    ? ` · ${boxNames.get(next.medicine.device_id)}`
                    : ""}
                </span>
              </p>
            </div>
          </div>
        ) : s.total > 0 && s.taken === s.total ? (
          <div className="mt-3 flex items-center gap-2 rounded-xl bg-taken-soft p-3 text-lg font-bold text-taken-foreground">
            <PartyPopper className="size-7" aria-hidden /> {t("allDone")}
          </div>
        ) : null}
        {s.total > 0 && (
          <div className="mt-3">
            <div className="mb-2 flex justify-between text-base font-semibold">
              <span>{t("todayProgress")}</span>
              <span className="tabular-nums">
                {s.taken}/{s.total}
              </span>
            </div>
            <Progress value={(s.taken / s.total) * 100} className="h-2.5 bg-card" />
          </div>
        )}
      </section>

      <section className="grid grid-cols-2 gap-3 sm:grid-cols-4">
        <StatTile label={t("taken")} value={s.taken} tone="taken" />
        <StatTile label={t("pending")} value={s.pending} tone="pending" />
        {s.partial > 0 && <StatTile label={t("partial")} value={s.partial} tone="pending" />}
        <StatTile label={t("missed")} value={s.missed} tone="missed" />
        <StatTile
          label={t("adherence")}
          value={s.adherence === null ? "—" : `${s.adherence}%`}
          tone="primary"
        />
      </section>

      <div className="grid gap-5 xl:grid-cols-[minmax(0,1fr)_minmax(16rem,22rem)]">
        <section className="min-w-0">
          <h2 className="mb-4 text-2xl font-bold">{t("todaySchedule")}</h2>
          {isLoading ? (
            <p className="text-lg text-muted-foreground">{t("loading")}</p>
          ) : doses.length === 0 ? (
            <EmptyState
              icon={<Pill className="size-8" />}
              title={t("noDosesToday")}
              action={
                <Button asChild size="lg">
                  <Link to="/medicines">
                    <Plus aria-hidden /> {t("addFirstMedicine")}
                  </Link>
                </Button>
              }
            />
          ) : (
            <div className="space-y-3">
              {realBoxes.map((device) => {
                const rounds = groups.filter(
                  (group) =>
                    group.grouped &&
                    group.deviceId === device.id &&
                    group.compartment &&
                    group.compartment <= 6,
                );
                if (!rounds.length) return null;
                return (
                  <section key={device.id} className="space-y-3">
                    <h3 className="text-xl font-bold">{device.name}</h3>
                    {rounds.map((group) => (
                      <BoxRoundCard
                        key={`${group.compartment}/${group.date}`}
                        device={device}
                        compartment={group.compartment!}
                        date={group.date}
                        doses={group.doses}
                        now={now}
                      />
                    ))}
                  </section>
                );
              })}
              {(devices.data ?? []).map((device) => {
                const remaining = remainingDoses.filter(
                  (dose) => dose.medicine.device_id === device.id,
                );
                if (!remaining.length) return null;
                return (
                  <section
                    key={device.id}
                    className={
                      device.mode === "simulated"
                        ? "space-y-3 rounded-2xl border border-dashed border-sim bg-sim-soft p-3"
                        : "space-y-3"
                    }
                  >
                    <h3 className="flex flex-wrap items-center gap-2 text-xl font-bold">
                      {device.name} {device.mode === "simulated" && <SimBadge />}
                    </h3>
                    {remaining.map(renderDose)}
                  </section>
                );
              })}
              {remainingDoses
                .filter(
                  (dose) => !devices.data?.some((device) => device.id === dose.medicine.device_id),
                )
                .map(renderDose)}
            </div>
          )}
        </section>
        <aside>
          <HardwareSummary devices={devices.data ?? []} now={now} />
        </aside>
      </div>
    </div>
  );
}
