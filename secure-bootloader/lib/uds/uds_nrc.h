/* SPDX-License-Identifier: Apache-2.0 */
/* UDS negative response codes used by the bootloader (ISO 14229-1 Annex A,
 * as publicly documented by python-udsoncan). */
#ifndef TSN_UDS_NRC_H
#define TSN_UDS_NRC_H

#define NRC_SERVICE_NOT_SUPPORTED         0x11u
#define NRC_SUBFUNCTION_NOT_SUPPORTED     0x12u
#define NRC_INCORRECT_LENGTH              0x13u
#define NRC_CONDITIONS_NOT_CORRECT        0x22u
#define NRC_REQUEST_SEQUENCE_ERROR        0x24u
#define NRC_REQUEST_OUT_OF_RANGE          0x31u
#define NRC_SECURITY_ACCESS_DENIED        0x33u
#define NRC_INVALID_KEY                   0x35u
#define NRC_EXCEEDED_ATTEMPTS             0x36u
#define NRC_TIME_DELAY_NOT_EXPIRED        0x37u
#define NRC_UPLOAD_DOWNLOAD_NOT_ACCEPTED  0x70u
#define NRC_TRANSFER_DATA_SUSPENDED       0x71u
#define NRC_GENERAL_PROGRAMMING_FAILURE   0x72u
#define NRC_WRONG_BLOCK_SEQUENCE_COUNTER  0x73u
#define NRC_RESPONSE_PENDING              0x78u
#define NRC_SERVICE_NOT_IN_SESSION        0x7Fu
#define NRC_VOLTAGE_TOO_LOW               0x93u

#endif /* TSN_UDS_NRC_H */
