<?php

namespace App\Services;

use App\Models\AttendanceConflictResolution;
use App\Models\AttendanceLog;
use App\Models\Employee;
use App\Models\User;
use Illuminate\Support\Facades\DB;
use Illuminate\Validation\ValidationException;

class FacultyDeletionService
{
    public function delete(int $employeeId, User $actor, bool $archived = false): void
    {
        DB::transaction(function () use ($employeeId, $actor, $archived) {
            app(SemesterManagementService::class)->lock();
            $employee = Employee::withoutGlobalScope('not_archived')
                ->when($archived, fn ($query) => $query->whereNotNull('archived_at'), fn ($query) => $query->whereNull('archived_at'))
                ->lockForUpdate()->findOrFail($employeeId);
            $accountIds = User::withoutGlobalScopes()->where('employee_id', $employeeId)->lockForUpdate()->pluck('id');
            if ($accountIds->contains($actor->id)) {
                throw ValidationException::withMessages(['employee' => 'You cannot delete the faculty profile linked to your own account.']);
            }

            $logs = AttendanceLog::withoutGlobalScopes()->where('employee_id', $employeeId)->select('id');
            AttendanceConflictResolution::whereIn('kept_attendance_log_id', $logs)
                ->orWhereIn('voided_attendance_log_id', $logs)->delete();
            foreach (['faculty_term_assignments', 'faculty_schedule_versions', 'semester_day_snapshots', 'semester_events'] as $table) {
                DB::table($table)->where('employee_id', $employeeId)->delete();
            }

            $employee->delete();
            DB::table('sessions')->whereIn('user_id', $accountIds)->delete();
            User::withoutGlobalScopes()->whereIn('id', $accountIds)->delete();
            DB::table('audit_trails')->insert([
                'action' => 'faculty.deleted', 'table_name' => 'employees', 'record_id' => $employeeId,
                'description' => "Permanently deleted faculty #{$employeeId} by administrator #{$actor->id}.",
                'created_at' => now(), 'updated_at' => now(),
            ]);
        }, 3);
    }
}
