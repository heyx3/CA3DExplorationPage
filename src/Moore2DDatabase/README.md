# Moore 2D Database

A large database of possible rules for a binary 2D radius-1 anisotropic CA,
  e.g. as part of the [Layered Moore](../../README.md#Layered-Moore) automata.
This database comes as a C++ header and source file (and .inl file containing the bulk of the binary data).

The rules are first broken up into large families, in a particular order
  (roughly most-specific to least-specific, with the last being a grab-bag of misfits).
Then each family sorts its rules using up to 4 scalar parameters.
The specific families, parameters, and tooltips for all of them are stored in the header.

You can pick a rule based on family+parameters with `Moore2DDatabase::FindBestRule()`,
  however be aware that some areas of the parameter space are quite underpopulated
  so certain requested parameters cannot be satisfied very well.