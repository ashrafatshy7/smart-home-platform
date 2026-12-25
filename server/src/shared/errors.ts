// An error the app may see: a status and a stable code, never internal details.
export class ApiError extends Error {
  constructor(
    public readonly status: number,
    public readonly code: string,
  ) {
    super(code);
  }
}
export const notFound = () => new ApiError(404, 'not_found');
