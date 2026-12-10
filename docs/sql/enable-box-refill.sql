-- Ask Lovable to apply this function in a new migration.
-- Uses existing tables and can_access(owner_id).
BEGIN;
CREATE OR REPLACE FUNCTION public.confirm_box_compartment_manually(
  _device_id uuid, _compartment integer, _date date, _command_id uuid, _actor_id uuid
) RETURNS integer LANGUAGE plpgsql SECURITY DEFINER SET search_path = public AS $$
DECLARE
  v_owner uuid; v_timezone text; v_slot text; v_count integer; v_matched integer;
  v_source public.dose_source; v_control jsonb;
BEGIN
  -- Service-only entry point. The server authorizes _actor_id via existing can_access RLS first.
  IF _actor_id IS NULL OR _compartment NOT BETWEEN 1 AND 6
     OR _compartment IS NULL OR _date IS NULL OR _command_id IS NULL THEN
    RAISE EXCEPTION 'Invalid request';
  END IF;
  SELECT d.owner_id, COALESCE(p.timezone, 'Asia/Bangkok') INTO v_owner, v_timezone
  FROM public.devices d LEFT JOIN public.profiles p ON p.id = d.owner_id
  WHERE d.id = _device_id AND d.mode = 'real' FOR UPDATE OF d;
  IF v_owner IS NULL THEN
    RAISE EXCEPTION 'Box not accessible';
  END IF;
  IF _date > (now() AT TIME ZONE v_timezone)::date THEN
    RAISE EXCEPTION 'Confirmation date is in the future';
  END IF;
  v_slot := (ARRAY['morning_before','morning_after','afternoon_before',
    'afternoon_after','evening_before','evening_after'])[_compartment];
  v_source := CASE WHEN _actor_id = v_owner THEN 'app'::public.dose_source
                  ELSE 'caregiver'::public.dose_source END;
  WITH eligible AS MATERIALIZED (
    SELECT s.id AS schedule_id, m.id AS medicine_id, s.slot
    FROM public.medication_schedules s JOIN public.medicines m ON m.id = s.medicine_id
    WHERE m.device_id = _device_id AND m.owner_id = v_owner AND s.owner_id = v_owner AND m.active
      AND s.box_slot = v_slot AND (s.ends_on IS NULL OR s.ends_on > _date)
      AND extract(dow FROM _date)::integer = ANY(s.days_of_week)
      AND (s.created_at AT TIME ZONE v_timezone) <= (_date + s.dose_time)
  ), inserted AS (
    INSERT INTO public.dose_logs(owner_id,schedule_id,medicine_id,scheduled_date,slot,source,device_id,confirmed_by)
    SELECT v_owner,e.schedule_id,e.medicine_id,_date,e.slot,v_source,_device_id,_actor_id
    FROM eligible e ON CONFLICT DO NOTHING RETURNING medicine_id
  ), quantities AS (
    SELECT medicine_id,count(*) AS doses FROM inserted GROUP BY medicine_id
  ), decremented AS (
    UPDATE public.medicines m SET quantity = greatest(0,m.quantity-(m.pills_per_dose*q.doses)::integer)
    FROM quantities q WHERE m.id=q.medicine_id RETURNING m.id
  )
  SELECT count(*),(SELECT count(*) FROM eligible) INTO v_count,v_matched FROM inserted;
  IF v_matched=0 THEN RAISE EXCEPTION 'No medicines scheduled in this compartment'; END IF;
  SELECT COALESCE(last_status->'box_control'->_compartment::text,'{}'::jsonb)
    INTO v_control FROM public.devices WHERE id=_device_id;
  v_control := (v_control - 'error') || jsonb_build_object('command',
    jsonb_build_object('id',_command_id,'type','confirm_taken',
      'compartment',_compartment,'scheduledDate',_date,
      'sequence',COALESCE((v_control->'command'->>'sequence')::bigint,0)+1));
  UPDATE public.devices SET last_status=jsonb_set(
    COALESCE(last_status,'{}'::jsonb),'{box_control}',
    COALESCE(last_status->'box_control','{}'::jsonb) ||
      jsonb_build_object(_compartment::text,v_control))
  WHERE id=_device_id;
  IF v_count>0 THEN
    INSERT INTO public.device_events(device_id,owner_id,event_type,payload,source)
    VALUES(_device_id,v_owner,'dose_confirmed',jsonb_build_object(
      'compartment',_compartment,'scheduled_date',_date,'medicines',v_count,
      'confirmed_by',_actor_id,'confirmation_source',v_source),'real');
  END IF;
  RETURN v_count;
END;
$$;
REVOKE ALL ON FUNCTION public.confirm_box_compartment_manually(uuid,integer,date,uuid,uuid) FROM PUBLIC,anon,authenticated;
GRANT EXECUTE ON FUNCTION public.confirm_box_compartment_manually(uuid,integer,date,uuid,uuid) TO service_role;
COMMIT;
