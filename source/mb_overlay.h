#ifndef MB_OVERLAY_H
#define MB_OVERLAY_H

void mb_overlay_draw(int fb_w, int fb_h);
#ifdef MB_BACKEND_DEKO3D
/* Records FPS update + crisp green HUD directly onto an arbitrary DkCmdBuf / color target. */
void mb_overlay_record_dk(void *dk_cmdbuf, const void *dk_target_view, int fb_w, int fb_h);
#endif

#endif /* MB_OVERLAY_H */
