package v1alpha1

import (
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/runtime"
)

// DeepCopyInto copies all fields of DeterministicRun into out (no controller-gen in this repo).
func (in *DeterministicRun) DeepCopyInto(out *DeterministicRun) {
	*out = *in
	out.TypeMeta = in.TypeMeta
	in.ObjectMeta.DeepCopyInto(&out.ObjectMeta)
	in.Spec.DeepCopyInto(&out.Spec)
	out.Status = in.Status
}

func (in *DeterministicRunSpec) DeepCopyInto(out *DeterministicRunSpec) {
	*out = *in
	if in.Workload.Command != nil {
		out.Workload.Command = make([]string, len(in.Workload.Command))
		copy(out.Workload.Command, in.Workload.Command)
	}
	if in.AddSysPtrace != nil {
		v := *in.AddSysPtrace
		out.AddSysPtrace = &v
	}
	if in.NodeSelector != nil {
		out.NodeSelector = make(map[string]string, len(in.NodeSelector))
		for k, v := range in.NodeSelector {
			out.NodeSelector[k] = v
		}
	}
}

func (in *DeterministicRun) DeepCopy() *DeterministicRun {
	if in == nil {
		return nil
	}
	out := new(DeterministicRun)
	in.DeepCopyInto(out)
	return out
}

func (in *DeterministicRun) DeepCopyObject() runtime.Object {
	if c := in.DeepCopy(); c != nil {
		return c
	}
	return nil
}

func (in *DeterministicRunList) DeepCopyObject() runtime.Object {
	if in == nil {
		return nil
	}
	out := new(DeterministicRunList)
	out.TypeMeta = in.TypeMeta
	in.ListMeta.DeepCopyInto(&out.ListMeta)
	if in.Items != nil {
		out.Items = make([]DeterministicRun, len(in.Items))
		for i := range in.Items {
			in.Items[i].DeepCopyInto(&out.Items[i])
		}
	}
	return out
}

var _ = metav1.TypeMeta{}
