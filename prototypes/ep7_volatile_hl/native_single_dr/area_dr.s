.text
.global ep7dr_area_live_compact_bridge
ep7dr_area_live_compact_bridge:
 movm [d2,d3,a2,a3,other],(sp)
 mov psw,d2
 add -16,sp
 mov d2,(16,sp)
 mov (72,sp),d0             /* Old SP+8: frozen native live owner. */
 mov (68,sp),d1             /* Old SP+4: caller's compact record. */
 call _ep7dr_area_live_compact,[],0
 mov (16,sp),d2
 add 16,sp
 mov d2,psw
 movm (sp),[d2,d3,a2,a3,other]
 jmp ep7dr_015_live_setter_bridge
