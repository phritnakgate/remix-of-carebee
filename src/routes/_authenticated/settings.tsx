import { createFileRoute } from "@tanstack/react-router";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useState, type FormEvent } from "react";
import { toast } from "sonner";

import { LangSwitch } from "@/components/lang-switch";
import { PageHeader } from "@/components/med-ui";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Label } from "@/components/ui/label";
import { Select, SelectContent, SelectItem, SelectTrigger, SelectValue } from "@/components/ui/select";
import type { Database } from "@/integrations/supabase/types";
import { useActiveBox } from "@/lib/active-box";
import { useI18n } from "@/lib/i18n";
import { ownProfileQuery } from "@/lib/profile-query";
import { profileTimezones } from "@/lib/profile";
import { saveOwnProfile } from "@/lib/profile.functions";

export const Route = createFileRoute("/_authenticated/settings")({
  head: () => ({
    meta: [
      { title: "Settings — Smart Medicine Reminder Box" },
      { name: "description", content: "Manage your profile, time zone and language." },
      { property: "og:title", content: "Settings — Smart Medicine Reminder Box" },
      { property: "og:description", content: "Manage your profile, time zone and language." },
    ],
  }),
  component: SettingsPage,
});

type Profile = Database["public"]["Tables"]["profiles"]["Row"];

function SettingsPage() {
  const { t } = useI18n();
  const { ownerId } = useActiveBox();
  const qc = useQueryClient();
  const options = ownProfileQuery(ownerId);
  const { queryKey } = options;
  const { data: me, isError } = useQuery(options);
  const [edits, setEdits] = useState<Partial<Pick<Profile, "display_name" | "phone" | "timezone">>>({});
  const [saving, setSaving] = useState(false);
  const profileLocked = saving || me === undefined;
  const profile = {
    display_name: edits.display_name ?? me?.display_name ?? "",
    phone: edits.phone ?? me?.phone ?? "",
    timezone: edits.timezone ?? me?.timezone ?? "Asia/Bangkok",
  };
  const timezones = [...new Set([...profileTimezones, profile.timezone])];

  async function saveProfile(e: FormEvent) {
    e.preventDefault();
    if (profileLocked) return;
    setSaving(true);
    try {
      const saved = await saveOwnProfile({ data: profile });
      await qc.cancelQueries({ queryKey });
      qc.setQueryData(queryKey, saved);
      await qc.invalidateQueries({ queryKey });
      setEdits({});
      toast.success(t("saved"));
    } catch {
      toast.error(t("profileSaveFailed"));
    } finally {
      setSaving(false);
    }
  }

  return (
    <div className="space-y-5 sm:space-y-6">
      <PageHeader title={t("settings")} />

      <section className="rounded-2xl border bg-card p-3.5 sm:p-4 shadow-soft">
        <h2 className="text-xl font-bold">{t("profile")}</h2>
        {isError && me === undefined && <p role="alert" className="mt-2 text-sm text-destructive">{t("profileLoadFailed")}</p>}
        <form onSubmit={saveProfile} className="mt-4 grid gap-4 sm:grid-cols-2">
          <div className="space-y-2">
            <Label htmlFor="dn" className="text-base font-semibold">{t("displayName")}</Label>
            <Input id="dn" maxLength={60} value={profile.display_name} disabled={profileLocked} onChange={(e) => setEdits({ ...edits, display_name: e.target.value })} className="h-11 text-base" />
          </div>
          <div className="space-y-2">
            <Label htmlFor="ph" className="text-base font-semibold">{t("phone")}</Label>
            <Input id="ph" type="tel" maxLength={20} value={profile.phone} disabled={profileLocked} onChange={(e) => setEdits({ ...edits, phone: e.target.value })} className="h-11 text-base" />
          </div>
          <div className="space-y-2">
            <Label htmlFor="tz" className="text-base font-semibold">{t("timezone")}</Label>
            <Select value={profile.timezone} disabled={profileLocked} onValueChange={(v) => setEdits({ ...edits, timezone: v })}>
              <SelectTrigger id="tz" className="h-11 text-base"><SelectValue /></SelectTrigger>
              <SelectContent>
                {timezones.map((z) => <SelectItem key={z} value={z}>{z}</SelectItem>)}
              </SelectContent>
            </Select>
          </div>
          <div className="space-y-2">
            <span className="block text-base font-semibold">{t("language")}</span>
            <LangSwitch />
          </div>
          <div className="sm:col-span-2">
            <Button type="submit" disabled={profileLocked}>{t(saving ? "loading" : "save")}</Button>
          </div>
        </form>
      </section>
    </div>
  );
}
