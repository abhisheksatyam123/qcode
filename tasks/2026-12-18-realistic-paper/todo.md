# QCode Paper -> realistic paper (user mock-up + recycled-paper photo)
- [x] Extract the user's mock-up from the session DB (read-only); sample panel colours / texture (sample_ref.py)
- [x] Recycled-paper photo (dreamstime thumb): watermarked stock preview -> used for measurements only, not shipped
- [x] Procedural texture generator scripts/gen_paper_textures.py, tuned to the photo's statistics (analyze_texture.py)
- [x] CSS: one realistic paper base for both paper themes; Ink & Paper extras kept; QCode Paper -> ui "paper" + sampled palette
- [x] Verify (Chromium + Firefox, iPad 1180 + phone 412): panel colours vs mock-up, torn edge, contrast audit incl. dialogs, other themes identical
- [x] Build qcode (theme table), deploy WebUI
