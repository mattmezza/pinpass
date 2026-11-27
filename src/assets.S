.section .rodata
.macro asset name, file
.global \name
.global \name\()_end
\name:
.incbin "\file"
\name\()_end:
.endm
asset geist, "assets/Geist-Regular.ttf"
asset geist_bold, "assets/Geist-SemiBold.ttf"
asset geist_mono, "assets/GeistMono-Regular.ttf"
asset lock_icon, "assets/lock-closed.svg"
asset shield_icon, "assets/shield-check.svg"
asset info_icon, "assets/information-circle.svg"
asset default_config, "config.ini"
.section .note.GNU-stack,""
