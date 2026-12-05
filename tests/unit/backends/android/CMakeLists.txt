# The entry classifier is portable; the redirect itself runs only on device.
nekomata_add_unit_test(
  NAME unit.backends.android.entry_patch
  SOURCES entry_patch.cpp
  PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src"
  LIBRARIES nekomata::neko)

nekomata_add_unit_test(
  NAME unit.backends.android.entry_transaction
  SOURCES entry_transaction.cpp
  PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src"
  LIBRARIES nekomata::neko)
