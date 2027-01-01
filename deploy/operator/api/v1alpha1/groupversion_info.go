// Package v1alpha1 contains API Schema definitions for the wb.dev v1alpha1 API group.
package v1alpha1

import (
	metav1 "k8s.io/apimachinery/pkg/apis/meta/v1"
	"k8s.io/apimachinery/pkg/runtime"
	"k8s.io/apimachinery/pkg/runtime/schema"
)

var (
	GroupVersion  = schema.GroupVersion{Group: "wb.dev", Version: "v1alpha1"}
	SchemeBuilder = &schemeBuilder{}
	AddToScheme   = SchemeBuilder.AddToScheme
)

type schemeBuilder struct{}

func (b *schemeBuilder) AddToScheme(s *runtime.Scheme) error {
	s.AddKnownTypes(GroupVersion,
		&DeterministicRun{},
		&DeterministicRunList{},
	)
	metav1.AddToGroupVersion(s, GroupVersion)
	return nil
}
