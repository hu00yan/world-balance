// Package v1alpha1 — the DeterministicRun API: one Chaos Mesh experiment, compiled into a
// detsim-seed and run as a deterministic Kubernetes Job.
package v1alpha1

import (
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
)

// Workload is what the deterministic run executes after the seed is compiled.
type Workload struct {
	Image   string   `json:"image"`
	Command []string `json:"command,omitempty"`
}

// DeterministicRunSpec is the desired state of one deterministic run.
type DeterministicRunSpec struct {
	// Chaos is the Chaos Mesh experiment (chaos-mesh.org/v1alpha1) as YAML text.
	Chaos string `json:"chaos"`
	// Workload is the container image the Job runs with the compiled seed.
	Workload Workload `json:"workload"`
	// Repeat is how many identical runs must match (default 2).
	Repeat int32 `json:"repeat,omitempty"`
	// TTLSecondsAfterFinished deletes the Job after it completes (0 = keep).
	TTLSecondsAfterFinished int32 `json:"ttlSecondsAfterFinished,omitempty"`
	// ImagePullPolicy for the workload container.
	ImagePullPolicy string `json:"imagePullPolicy,omitempty"`
	// ExpectExit is the target exit code that counts as a successful run (default 0).
	ExpectExit int32 `json:"expectExit,omitempty"`
	// NodeSelector pins the Job pod to matching nodes (for multi-node clusters where the
	// runner image is imported node-locally or the run must land on a specific host).
	NodeSelector map[string]string `json:"nodeSelector,omitempty"`
	// AddSysPtrace adds CAP_SYS_PTRACE to the workload container (the ptrace tracer needs it).
	AddSysPtrace *bool `json:"addSysPtrace,omitempty"`
}

// DeterministicRunStatus is what the run produced.
type DeterministicRunStatus struct {
	// Phase is Pending, Running, Succeeded, Failed or Refused.
	Phase string `json:"phase,omitempty"`
	// PlanHash is the FNV-1a hash of the compiled detsim-seed.
	PlanHash string `json:"planHash,omitempty"`
	// TraceHash is the hash of the first repeat's trace.
	TraceHash string `json:"traceHash,omitempty"`
	// Match is true when every repeat produced the same trace.
	Match *bool `json:"match,omitempty"`
	// Message is the runner's verdict line (or the refusal reason).
	Message string `json:"message,omitempty"`
	// JobName is the Job the controller created.
	JobName string `json:"jobName,omitempty"`
	// ObservedGeneration is the spec generation this status describes.
	ObservedGeneration int64 `json:"observedGeneration,omitempty"`
}

// +kubebuilder:object:root=true
// +kubebuilder:subresource:status
// +kubebuilder:printcolumn:name="Phase",type=string,JSONPath=`.status.phase`
// +kubebuilder:printcolumn:name="Plan",type=string,JSONPath=`.status.planHash`
// +kubebuilder:printcolumn:name="Trace",type=string,JSONPath=`.status.traceHash`
// +kubebuilder:printcolumn:name="Match",type=boolean,JSONPath=`.status.match`

// DeterministicRun is a single deterministic run.
type DeterministicRun struct {
	metav1.TypeMeta   `json:",inline"`
	metav1.ObjectMeta `json:"metadata,omitempty"`

	Spec   DeterministicRunSpec   `json:"spec,omitempty"`
	Status DeterministicRunStatus `json:"status,omitempty"`
}

// +kubebuilder:object:root=true

// DeterministicRunList contains a list of DeterministicRun.
type DeterministicRunList struct {
	metav1.TypeMeta `json:",inline"`
	metav1.ListMeta `json:"metadata,omitempty"`
	Items           []DeterministicRun `json:"items"`
}

func UseRepeat(r *DeterministicRun) int32 {
	if r.Spec.Repeat <= 0 {
		return 2
	}
	return r.Spec.Repeat
}

func UseSysPtrace(r *DeterministicRun) bool {
	if r.Spec.AddSysPtrace == nil {
		return true
	}
	return *r.Spec.AddSysPtrace
}
