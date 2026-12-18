#!/usr/bin/env python3
"""Integration checks for the UF2 handoff exercised by uf2_eject_test.py."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
MSC_SOURCE = (ROOT / "src" / "usb" / "msc_uf2.c").read_text()
USB_SOURCE = (ROOT / "src" / "usb" / "usb.c").read_text()
GHOSTFAT_SOURCE = (ROOT / "src" / "usb" / "uf2" / "ghostfat.c").read_text()
TINYUSB_MSC_SOURCE = (
    ROOT / "lib" / "tinyusb" / "src" / "class" / "msc" / "msc_device.c"
).read_text()
TINYUSB_MSC_HEADER = (
    ROOT / "lib" / "tinyusb" / "src" / "class" / "msc" / "msc_device.h"
).read_text()

def source_guards() -> None:
    callback_start = MSC_SOURCE.index("void tud_msc_write10_complete_cb")
    callback_end = MSC_SOURCE.index("void tud_msc_scsi_complete_cb", callback_start)
    write_complete = MSC_SOURCE[callback_start:callback_end]
    app_branch = write_complete[write_complete.index("}else"):]
    if "defer_app_completion();" not in app_branch:
        raise AssertionError("application UF2 completion must enter the idle handoff")
    if app_branch.index("defer_app_completion();") >= app_branch.index("return;"):
        raise AssertionError("application completion must return before the immediate reset path")

    boot_branch_start = write_complete.index(
        "if ( _wr_state.updateKind == UF2_UPDATE_KIND_BOOTLOADER )"
    )
    boot_branch_end = write_complete.index("}else", boot_branch_start)
    boot_branch = write_complete[boot_branch_start:boot_branch_end]
    if "bootloader_copy_staged(bootloader_staging_address());" not in boot_branch:
        raise AssertionError("bootloader UF2 must hand off the verified stage immediately")
    copy = MSC_SOURCE[MSC_SOURCE.index("void bootloader_copy_staged(uintptr_t source)"):callback_start]
    for required in ("SD_MBR_COMMAND_COPY_BL", "sd_mbr_command(&command);"):
        if required not in copy:
            raise AssertionError("bootloader UF2 must retain immediate COPY_BL semantics")

    for required in (
        "void uf2_poll_app_completion(void)",
        "_app_completion_pending && !_app_msc_command_active",
        "board_millis() - _app_completion_last_activity >= UF2_APP_COMPLETION_IDLE_MS",
        "void tud_msc_command_begin_cb",
        "void tud_msc_command_complete_cb",
        "void tud_msc_reset_cb",
        "_app_completion_last_activity = board_millis();",
        "case 0x35: // SCSI SYNCHRONIZE CACHE (10)",
        "void tud_msc_scsi_complete_cb",
        "take_pending_app_completion()",
    ):
        if required not in MSC_SOURCE:
            raise AssertionError(f"missing clean-handoff guard: {required}")

    for stale_guard in ("_app_write10_active", "_app_scsi_status_active"):
        if stale_guard in MSC_SOURCE:
            raise AssertionError(f"narrow command guard survived: {stale_guard}")

    begin = MSC_SOURCE[
        MSC_SOURCE.index("void tud_msc_command_begin_cb") :
        MSC_SOURCE.index("void tud_msc_command_complete_cb")
    ]
    complete = MSC_SOURCE[
        MSC_SOURCE.index("void tud_msc_command_complete_cb") :
        MSC_SOURCE.index("void tud_msc_reset_cb")
    ]
    reset = MSC_SOURCE[
        MSC_SOURCE.index("void tud_msc_reset_cb") :
        MSC_SOURCE.index("// tinyusb callbacks")
    ]
    finish = MSC_SOURCE[
        MSC_SOURCE.index("static void finish_msc_command(void)") :
        MSC_SOURCE.index("// TinyUSB invokes these around every valid MSC command")
    ]
    if "_app_msc_command_active = true;" not in begin:
        raise AssertionError("every accepted CBW must open the command guard")
    if "finish_msc_command();" not in complete or "_app_msc_command_active = false;" not in finish:
        raise AssertionError("an accepted CSW must close the command guard")
    if "finish_msc_command();" not in reset:
        raise AssertionError("transport reset must release an abandoned command")
    if "_app_completion_after_eject = false;" not in finish:
        raise AssertionError("transport reset must cancel an incomplete eject")
    if any(operation in reset + finish for operation in (
        "_app_completion_pending = false", "take_pending_app_completion",
    )):
        raise AssertionError("transport reset must not bless or cancel a complete image")

    for declaration in (
        "tud_msc_command_begin_cb(uint8_t lun, uint8_t const scsi_cmd[16]);",
        "tud_msc_command_complete_cb(uint8_t lun, uint8_t const scsi_cmd[16]);",
        "tud_msc_reset_cb(void);",
    ):
        if declaration not in TINYUSB_MSC_HEADER:
            raise AssertionError(f"missing TinyUSB lifecycle API: {declaration}")

    cbw_valid = TINYUSB_MSC_SOURCE.index(
        "xferred_bytes == sizeof(msc_cbw_t) && p_cbw->signature == MSC_CBW_SIGNATURE"
    )
    command_begin = TINYUSB_MSC_SOURCE.index(
        "if (tud_msc_command_begin_cb) tud_msc_command_begin_cb", cbw_valid
    )
    parse_command = TINYUSB_MSC_SOURCE.index(
        "/*------------- Parse command and prepare DATA -------------*/", command_begin
    )
    if not cbw_valid < command_begin < parse_command:
        raise AssertionError("command guard must begin after validation and before SCSI work")

    specialized_complete = TINYUSB_MSC_SOURCE.index(
        "switch(p_cbw->command[0])", command_begin
    )
    command_complete = TINYUSB_MSC_SOURCE.index(
        "if (tud_msc_command_complete_cb) tud_msc_command_complete_cb",
        specialized_complete,
    )
    next_cbw = TINYUSB_MSC_SOURCE.index(
        "TU_ASSERT( prepare_cbw(rhport, p_msc) );", command_complete
    )
    if not specialized_complete < command_complete < next_cbw:
        raise AssertionError("command guard must end after specialized completion and before next CBW")
    reset_hooks = re.findall(
        r"\bif\s*\(\s*tud_msc_reset_cb\s*\)\s*"
        r"(?:\{\s*tud_msc_reset_cb\s*\(\s*\)\s*;\s*\}"
        r"|tud_msc_reset_cb\s*\(\s*\)\s*;)",
        TINYUSB_MSC_SOURCE,
    )
    if len(reset_hooks) < 2:
        raise AssertionError("both BOT and USB bus resets must abandon command state")

    sync_case = MSC_SOURCE[
        MSC_SOURCE.index("case 0x35: // SCSI SYNCHRONIZE CACHE (10)") :
        MSC_SOURCE.index("default:", MSC_SOURCE.index("case 0x35: // SCSI SYNCHRONIZE CACHE (10)"))
    ]
    if "_app_completion_after_eject" in sync_case or "take_pending_app_completion" in sync_case:
        raise AssertionError("SYNCHRONIZE CACHE must not authorize immediate completion")

    scsi_complete = MSC_SOURCE[
        MSC_SOURCE.index("void tud_msc_scsi_complete_cb") :
        MSC_SOURCE.index("void tud_msc_capacity_cb")
    ]
    sync_complete = scsi_complete[
        scsi_complete.index("if (scsi_cmd[0] == 0x35)") :
        scsi_complete.index("if (_app_completion_after_eject")
    ]
    if "take_pending_app_completion" in sync_complete or "complete_app_update" in sync_complete:
        raise AssertionError("SYNCHRONIZE CACHE must not force completion before the write grace expires")

    init = USB_SOURCE.index("void usb_init(")
    session_init = USB_SOURCE.index("uf2_write_session_reset();", init)
    tusb_init = USB_SOURCE.index("tusb_init();", session_init)
    if not init < session_init < tusb_init:
        raise AssertionError("handoff state must be reset before TinyUSB callbacks")
    umount = USB_SOURCE.index("void tud_umount_cb")
    if "uf2_write_session_close();" not in USB_SOURCE[umount:]:
        raise AssertionError("physical disconnect must commit a complete application")

    # The handoff fix must not weaken the hardware-proven erase pacing.
    staging = GHOSTFAT_SOURCE[
        GHOSTFAT_SOURCE.index("static bool erase_bootloader_staging") :
        GHOSTFAT_SOURCE.index("static bool prepare_app_block")
    ]
    if staging.count("flash_nrf5x_erase(") != 1 or "return false;" not in staging:
        raise AssertionError("bootloader staging must still erase one page per retry")
    app_erase = GHOSTFAT_SOURCE[
        GHOSTFAT_SOURCE.index("case UF2_APP_FLASH_ERASE_PAGE:") :
        GHOSTFAT_SOURCE.index("case UF2_APP_FLASH_PROGRAM_BLOCK:")
    ]
    if "flash_nrf5x_erase(block->targetAddr, CODE_PAGE_SIZE);" not in app_erase:
        raise AssertionError("application UF2 must retain complete-page erasure")


def check_foreground_poll() -> None:
    boot = (ROOT / "lib/sdk11/components/libraries/bootloader_dfu/bootloader.c").read_text()
    wait = boot[boot.index("static void wait_for_events(void)"):boot.index("bool bootloader_app_is_valid(void)")]
    assert wait.index("tud_task();") < wait.index("tud_msc_write10_retry(msc_retry_generation);")
    assert wait.index("tud_msc_write10_retry(msc_retry_generation);") < wait.index("uf2_poll_app_completion();")
    assert wait.index("uf2_poll_app_completion();") < wait.index("bootloader_dfu_reset_if_quiet(")


if __name__ == "__main__":
    source_guards()
    check_foreground_poll()
    print("UF2 clean application-handoff regression passed")
