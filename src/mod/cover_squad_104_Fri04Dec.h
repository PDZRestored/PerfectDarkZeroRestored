// Generated (Fri 4 Dec): every cover and squad setting with its value in 1.0.4 (off for one that 1.0.4 did not have).
// Logged against the running values at every level start (gameplay_preset_Wed02Dec.cpp).
// (Wed 30 Dec, 2.0) a record of 1.0.4, not of what plays now: eight cover rows are on in Restored since 2.0.
#pragma once

namespace pdz::gameplay_preset
{
  struct CoverSquad
  {
    const char *name, *value_104;
    bool since_104;
  };
  inline constexpr CoverSquad kCoverSquad[] = {
      {"pdz_ai_cover_fix_grace", "true", false},
      {"pdz_ai_cover_fix_peek_roll", "true", false},
      {"pdz_ai_cover_fix_snapback", "true", false},
      {"pdz_ai_cover_fixes", "true", false},
      {"pdz_ally_prompt_grace_s_Sun29Nov", "0.5", false},
      {"pdz_ally_prompt_keep_deg_Sun29Nov", "4", false},
      {"pdz_carroll_orders_ai_Sat28Nov", "false", false},
      {"pdz_carroll_orders_cooldown_s_Sat28Nov", "5", false},
      {"pdz_carroll_orders_crosshair_Sun29Nov", "false", false},
      {"pdz_carroll_orders_follow_m_Sat28Nov", "3.9", false},
      {"pdz_carroll_orders_follow_walk_Sat28Nov", "1", false},
      {"pdz_carroll_orders_log_Sat28Nov", "false", false},
      {"pdz_carroll_orders_prompt_Sat28Nov", "false", false},
      {"pdz_carroll_orders_range_m_Sat28Nov", "15", false},
      {"pdz_carroll_orders_resume_Sun29Nov", "false", false},
      {"pdz_carroll_orders_view_deg_Sat28Nov", "35", false},
      {"pdz_cover_aim_anchor_Wed02Dec", "false", true},
      {"pdz_cover_aim_log_Tue01Dec", "false", true},
      {"pdz_cover_fire_log_Tue01Dec", "false", true},
      {"pdz_cover_fix_faced", "true", false},
      {"pdz_cover_fix_fan", "true", false},
      {"pdz_cover_fix_fresh_push", "true", false},
      {"pdz_cover_fix_stale", "true", false},
      {"pdz_cover_keep_aim_point_Tue01Dec", "false", true},
      {"pdz_cover_log", "false", false},
      {"pdz_cover_look_in_leans_Tue01Dec", "false", true},
      {"pdz_cover_null_clip_guard_Fri04Dec", "false", true},
      {"pdz_cover_queued_fire_Tue01Dec", "false", true},
      {"pdz_cover_rescan_fix_Fri04Dec", "false", true},
      {"pdz_cover_roll_camera_Tue01Dec", "false", true},
      {"pdz_cover_roll_camera_log_Wed02Dec", "false", true},
      {"pdz_cover_roll_chain_Wed02Dec", "false", true},
      {"pdz_cover_roll_entry_hold_a_Thu03Dec", "false", true},
      {"pdz_cover_roll_into_cover_Wed02Dec", "false", true},
      {"pdz_cover_roll_keep_crouch_Wed02Dec", "false", true},
      {"pdz_cover_roll_out_Tue01Dec", "false", true},
      {"pdz_cover_roll_side_cover_Thu03Dec", "false", true},
      {"pdz_cover_side_switch_threshold_Tue01Dec", "0.9", true},
      {"pdz_cover_snappy_Tue01Dec", "false", true},
      {"pdz_fix_ai_cover_min_distance", "true", false},
      {"pdz_fix_tu_cover_cooldown", "true", false},
      {"pdz_lab_no_squad_knowledge", "true", false},
      {"pdz_lab_stealth_squad_combat", "true", false},
      {"pdz_lab_stealth_squad_reach", "true", false},
      {"pdz_lab_stealth_squad_search_s", "60", false},
      {"pdz_squad_cross_Mon30Nov", "false", true},
      {"pdz_squad_cross_fade_Mon30Nov", "false", true},
      {"pdz_squad_cross_log_Mon30Nov", "false", true},
      {"pdz_squad_cross_rare_ring_Mon30Nov", "false", true},
      {"pdz_squad_cross_steady_Mon30Nov", "false", true},
      {"pdz_squad_cross_text_aside_Mon30Nov", "false", true},
      {"pdz_stealth_witness_any_squad", "true", false},
  };
} // namespace pdz::gameplay_preset
