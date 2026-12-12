import { queryOptions } from "@tanstack/react-query";

import { supabase } from "@/integrations/supabase/client";

export function ownProfileQuery(userId: string) {
  return queryOptions({
    queryKey: ["profile", userId],
    queryFn: async () => {
      const { data, error } = await supabase.from("profiles").select("*").eq("id", userId).maybeSingle();
      if (error) throw error;
      return data;
    },
  });
}
