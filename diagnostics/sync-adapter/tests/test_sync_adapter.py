import copy
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from sync_adapter import CameraStore, MutationCapability, SyncAdapter, SyncError, fixture_camera, sha256


class SyncAdapterTests(unittest.TestCase):
    def setUp(self):
        self.camera=fixture_camera(); self.adapter=SyncAdapter(self.camera)
        self.cap=MutationCapability("source-A", frozenset({"put_edit", "delete_edit", "delete_photo"}))
    def snapshot(self): return {n:(p.original,p.edit,p.revision) for n,p in self.camera.snapshot().items()}
    def confirmation(self, number, action, revision=None):
        revision=revision or self.adapter.inspect(number)["revision"]
        return f"source-A|{number}|{action}|{revision}"
    def test_first_import_and_identity_fields(self):
        result=self.adapter.import_sync()
        self.assertEqual(result["state"],"DONE"); self.assertEqual(len(result["results"]),2)
        item=self.adapter.inspect(1)
        self.assertEqual(set(item),{"source_id","mount_id","number","original_sha256","edit_sha256","revision","generation","available_actions"})
        local=self.adapter.local.records[("source-A",1)]
        self.assertEqual(local["last_successful_sync"],item["revision"]); self.assertEqual(local["local_edit_sha256"],item["edit_sha256"])
    def test_changed_sd_and_pc_and_both_are_distinguished(self):
        self.adapter.import_sync(); self.camera.mutate_external(1, edit=b"camera-edit")
        self.assertEqual(self.adapter.compare(1)["state"],"CAMERA_CHANGED")
        local_edit=b"pc-edit"; self.adapter.local.records[("source-A",1)]["last_successful_sync_edit_sha256"]=sha256(b"edit-one")
        self.assertEqual(self.adapter.compare(1, local_edit)["state"],"CONFLICT")
        self.assertEqual(self.adapter.resolve(1,"keep_both",local_edit)["state"],"RESOLVED")
    def test_missing_source_is_local_observation_and_not_recreated(self):
        self.adapter.import_sync(); before=self.adapter.local.snapshot(); self.camera.mutate_external(2, remove=True)
        self.assertEqual(self.adapter.local.snapshot(),before)
        with self.assertRaises(SyncError) as error: self.adapter.inspect(2)
        self.assertEqual(error.exception.code,"NOT_FOUND")
    def test_mount_replacement_rejects_old_card(self):
        self.adapter.import_sync(); item=self.adapter.inspect(1); self.camera.replace_mount("mount-B")
        with self.assertRaises(SyncError) as error: self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",item["revision"]),expected_revision=item["revision"],expected_mount_id="mount-A")
        self.assertEqual(error.exception.code,"WRONG_CARD"); self.assertEqual(self.snapshot()[1][1],b"edit-one")
    def test_interrupted_transfer_resume_has_per_item_results(self):
        result=self.adapter.import_sync(fail_after=1)
        self.assertEqual(result["state"],"DISCONNECTED"); self.assertEqual(result["cursor"],1); self.assertEqual(len(result["results"]),1)
        resumed=self.adapter.resume(); self.assertEqual(resumed["state"],"DONE"); self.assertEqual(resumed["results"][0]["number"],2)
    def test_cancel_resume(self):
        self.adapter.cancel(); cancelled=self.adapter.import_sync(); self.assertEqual(cancelled["state"],"CANCELLED"); self.assertEqual(cancelled["cursor"],0)
        resumed=self.adapter.resume(); self.assertEqual(resumed["state"],"DONE"); self.assertEqual(len(resumed["results"]),2)
    def test_retry_reconnect_only_repeats_safe_read(self):
        self.adapter.disconnect(); result=self.adapter.import_sync(reconnect=True)
        self.assertEqual(result["state"],"DONE"); self.assertEqual(self.adapter.reconnect_count,1)
        self.adapter.disconnect()
        with self.assertRaises(SyncError): self.adapter.import_sync(reconnect=False)
    def test_blocked_and_failed_mutations_preserve_fixture(self):
        item=self.adapter.inspect(1); before=self.snapshot()
        for capability, confirmation in ((None,self.confirmation(1,"delete_edit",item["revision"])),(self.cap,"")):
            with self.assertRaises(SyncError): self.adapter.prepare_mutation(1,"delete_edit",capability=capability,confirmation=confirmation,expected_revision=item["revision"])
            self.assertEqual(self.snapshot(),before)
        self.camera.fail_chunk_at=0
        op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,confirmation=self.confirmation(1,"put_edit",item["revision"]),expected_revision=item["revision"],edit_size=3,edit_sha256=sha256(b"new"))
        with self.assertRaises(SyncError): self.adapter.chunk(op["op_id"],op["digest"],0,b"new")
        self.assertEqual(self.snapshot(),before)

    def test_exact_confirmation_is_required_without_mutating_fixture(self):
        item=self.adapter.inspect(1); before=self.snapshot()
        with self.assertRaises(SyncError) as error:
            self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation="delete",expected_revision=item["revision"])
        self.assertEqual(error.exception.code,"BAD_CONFIRMATION")
        self.assertEqual(self.snapshot(),before); self.assertIsNone(self.camera.active_op)

    def test_failed_chunk_releases_operation_without_publishing(self):
        item=self.adapter.inspect(1); before=self.snapshot(); self.camera.fail_chunk_at=0
        op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,confirmation=self.confirmation(1,"put_edit",item["revision"]),expected_revision=item["revision"])
        with self.assertRaises(SyncError): self.adapter.chunk(op["op_id"],op["digest"],0,b"new")
        self.assertIsNone(self.camera.active_op); self.assertEqual(self.snapshot(),before)
        with self.assertRaises(SyncError) as error:
            self.adapter.commit(op["op_id"],op["digest"])
        self.assertEqual(error.exception.code,"IO_ERROR")
        self.assertEqual(self.snapshot(),before)
        self.camera.fail_chunk_at=None
        fresh=self.adapter.inspect(1)
        next_op=self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",fresh["revision"]),expected_revision=fresh["revision"])
        self.assertEqual(next_op["state"],"READY")

    def test_put_edit_rejects_declared_size_or_sha_mismatch_without_publishing(self):
        item=self.adapter.inspect(1); before=self.snapshot(); payload=b"replacement-edit"
        for declared_size, declared_sha in ((len(payload) + 1, sha256(payload)),
                                            (len(payload), sha256(b"different-edit"))):
            op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,
                confirmation=self.confirmation(1,"put_edit",item["revision"]),
                expected_revision=item["revision"], edit_size=declared_size,
                edit_sha256=declared_sha)
            self.adapter.chunk(op["op_id"],op["digest"],0,payload)
            with self.assertRaises(SyncError) as error:
                self.adapter.commit(op["op_id"],op["digest"])
            self.assertEqual(error.exception.code,"BAD_HASH")
            self.assertEqual(self.snapshot(),before)
            self.assertIsNone(self.camera.active_op)

    def test_identical_chunk_retry_is_idempotent_and_mismatch_or_gap_is_rejected(self):
        item=self.adapter.inspect(1); before=self.snapshot(); payload=b"replacement-edit"
        op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,
            confirmation=self.confirmation(1,"put_edit",item["revision"]),
            expected_revision=item["revision"], edit_size=len(payload), edit_sha256=sha256(payload))
        accepted=self.adapter.chunk(op["op_id"],op["digest"],0,payload[:5])
        repeated=self.adapter.chunk(op["op_id"],op["digest"],0,payload[:5])
        self.assertTrue(repeated["idempotent"])
        self.assertEqual(repeated["next_offset"],accepted["next_offset"])
        with self.assertRaises(SyncError) as error:
            self.adapter.chunk(op["op_id"],op["digest"],0,b"wrong")
        self.assertEqual(error.exception.code,"CONFLICT")
        with self.assertRaises(SyncError) as error:
            self.adapter.chunk(op["op_id"],op["digest"],accepted["next_offset"] + 1,b"gap")
        self.assertEqual(error.exception.code,"BAD_OFFSET")
        self.assertEqual(self.snapshot(),before)
        self.adapter.chunk(op["op_id"],op["digest"],accepted["next_offset"],payload[5:])
        self.assertEqual(self.adapter.commit(op["op_id"],op["digest"]),
                         self.adapter.commit(op["op_id"],op["digest"]))
        self.assertEqual(self.camera.snapshot()[1].original,b"original-one")
    def test_duplicate_operation_does_not_execute_twice(self):
        item=self.adapter.inspect(1); op=self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",item["revision"]),expected_revision=item["revision"])
        first=self.adapter.commit(op["op_id"],op["digest"]); second=self.adapter.commit(op["op_id"],op["digest"])
        self.assertEqual(first,second); self.assertIsNone(self.camera.snapshot()[1].edit)
    def test_stale_revision_and_wrong_card_fail_closed(self):
        item=self.adapter.inspect(1); self.camera.mutate_external(1,edit=b"new-camera-edit"); before=self.snapshot()
        with self.assertRaises(SyncError) as error: self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",item["revision"]),expected_revision=item["revision"])
        self.assertEqual(error.exception.code,"STALE"); self.assertEqual(self.snapshot(),before)
        fresh=self.adapter.inspect(1); self.camera.replace_mount("mount-B")
        with self.assertRaises(SyncError) as error: self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",fresh["revision"]),expected_revision=fresh["revision"],expected_mount_id="mount-A")
        self.assertEqual(error.exception.code,"WRONG_CARD"); self.assertEqual(self.snapshot(),before)
    def test_unsupported_mutation_and_unknown_operation(self):
        with self.assertRaises(SyncError) as error: self.adapter.prepare_mutation(1,"overwrite_original",capability=self.cap,confirmation="x")
        self.assertEqual(error.exception.code,"UNSUPPORTED")
        with self.assertRaises(SyncError) as error: self.adapter.status("unknown","bad")
        self.assertEqual(error.exception.code,"UNKNOWN_OP")
    def test_unknown_result_allows_status_only_and_blocks_repeat_commit(self):
        item=self.adapter.inspect(1); self.camera.lose_commit_ack=True
        op=self.adapter.prepare_mutation(1,"delete_edit",capability=self.cap,confirmation=self.confirmation(1,"delete_edit",item["revision"]),expected_revision=item["revision"])
        with self.assertRaises(SyncError) as error: self.adapter.commit(op["op_id"],op["digest"])
        self.assertEqual(error.exception.code,"AMBIGUOUS")
        status=self.adapter.status(op["op_id"],op["digest"]); self.assertTrue(status["ambiguous"]); self.assertEqual(status["state"],"DONE")
        with self.assertRaises(SyncError) as error: self.adapter.commit(op["op_id"],op["digest"])
        self.assertEqual(error.exception.code,"AMBIGUOUS")
    def test_put_edit_preserves_original_and_publishes_after_complete_transfer(self):
        item=self.adapter.inspect(1); original=self.camera.snapshot()[1].original
        new_edit=b"new-edit-bytes"; op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,confirmation=self.confirmation(1,"put_edit",item["revision"]),expected_revision=item["revision"],edit_size=len(new_edit),edit_sha256=sha256(new_edit))
        self.adapter.chunk(op["op_id"],op["digest"],0,new_edit[:4]); self.adapter.chunk(op["op_id"],op["digest"],4,new_edit[4:]); result=self.adapter.commit(op["op_id"],op["digest"])
        photo=self.camera.snapshot()[1]; self.assertEqual(result["state"],"DONE"); self.assertEqual(photo.original,original); self.assertEqual(photo.edit,new_edit)
    def test_repeated_chunk_requires_same_offset_and_failed_mutation_keeps_original(self):
        item=self.adapter.inspect(1); before=self.snapshot(); op=self.adapter.prepare_mutation(1,"put_edit",capability=self.cap,confirmation=self.confirmation(1,"put_edit",item["revision"]),expected_revision=item["revision"])
        self.adapter.chunk(op["op_id"],op["digest"],0,b"ab")
        with self.assertRaises(SyncError) as error: self.adapter.chunk(op["op_id"],op["digest"],0,b"different")
        self.assertEqual(error.exception.code,"BAD_OFFSET"); self.assertEqual(self.snapshot(),before)


if __name__ == "__main__": unittest.main()
